#include "RConExServer.h"
#include "RConExLog.h"

#include "Common/TcpSocketBuilder.h"
#include "Engine/Engine.h"
#include "HAL/PlatformTLS.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Net/Common/Sockets/SocketErrors.h"
#include "Sockets.h"
#include "SocketSubsystem.h"

namespace
{
	// A client that doesn't read its replies is disconnected once this much is waiting to be sent.
	constexpr int32 RConExMaxPendingSendSize = 1024 * 1024;

	// Collects log output produced on the owning thread while a console command runs,
	// so it can be sent back to the RCON client as the command response.
	class FRConExOutputCapture : public FOutputDevice
	{
	public:
		FRConExOutputCapture()
			: OwnerThreadId(FPlatformTLS::GetCurrentThreadId())
		{
		}

		virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			if (FPlatformTLS::GetCurrentThreadId() != OwnerThreadId)
			{
				return;
			}

			Output += V;
			Output += LINE_TERMINATOR;
		}

		// Makes GLog call Serialize directly on the thread that logs instead of queueing the line: UE 5 delivers queued
		// lines from its own log thread, after the command has returned. Other threads now call Serialize too, so it
		// must keep returning for them before it touches Output.
		virtual bool CanBeUsedOnMultipleThreads() const override
		{
			return true;
		}

		FString Output;

	private:
		uint32 OwnerThreadId;
	};
}

FRConExServer::FRConExServer()
{
}

FRConExServer::~FRConExServer()
{
	StopListening();
}

void FRConExServer::StartListening(int32 Port, const FString& InPassword)
{
	Password = InPassword;

	ListenSocket = FTcpSocketBuilder(TEXT("RConExListener"))
		.AsNonBlocking()
		.AsReusable()
		.BoundToPort(Port)
		.Listening(8)
		.Build();

	if (!ListenSocket)
	{
		UE_LOG(LogRConEx, Error, TEXT("[RConEx] Failed to start listening on port %d"), Port);
		return;
	}

	TickerHandle = FRConExTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FRConExServer::Tick), 0.0f);

	UE_LOG(LogRConEx, Log, TEXT("[RConEx] Listening on port %d"), Port);
}

void FRConExServer::StopListening()
{
	if (TickerHandle.IsValid())
	{
		FRConExTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		TickerHandle.Reset();
	}

	CloseConnection();

	if (ListenSocket)
	{
		ListenSocket->Close();
		ISocketSubsystem::Get()->DestroySocket(ListenSocket);
		ListenSocket = nullptr;
	}
}

bool FRConExServer::Tick(float DeltaTime)
{
	AcceptNewConnection();
	FlushSendBuffer();
	PollActiveConnection();
	return true;
}

void FRConExServer::AcceptNewConnection()
{
	bool bHasPendingConnection = false;
	if (!ListenSocket || !ListenSocket->HasPendingConnection(bHasPendingConnection) || !bHasPendingConnection)
	{
		return;
	}

	FSocket* NewSocket = ListenSocket->Accept(TEXT("RConExClient"));
	if (!NewSocket)
	{
		return;
	}

	if (ClientSocket)
	{
		// Only one connection is allowed at a time - reject this one.
		NewSocket->Close();
		ISocketSubsystem::Get()->DestroySocket(NewSocket);
		UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Rejected connection, another client is already connected"));
		return;
	}

	NewSocket->SetNonBlocking(true);
	ClientSocket = NewSocket;
	RecvBuffer.Reset();
	bAuthenticated = false;

	UE_LOG(LogRConEx, Log, TEXT("[RConEx] Client connected"));
}

void FRConExServer::PollActiveConnection()
{
	if (!ClientSocket)
	{
		return;
	}

	// Recv returns false once the client has closed the connection (or on a socket error), and true with no bytes when
	// nothing is waiting. HasPendingData can't decide whether to read: a closed connection has no pending bytes either.
	constexpr int32 ChunkSize = 4096;
	uint8 Chunk[ChunkSize];
	for (;;)
	{
		int32 BytesRead = 0;
		if (!ClientSocket->Recv(Chunk, ChunkSize, BytesRead))
		{
			UE_LOG(LogRConEx, Log, TEXT("[RConEx] Client disconnected"));
			CloseConnection();
			return;
		}

		if (BytesRead == 0)
		{
			break;
		}

		RecvBuffer.Append(Chunk, BytesRead);
	}

	for (;;)
	{
		FRConExPacket Packet;
		const ERConExExtractResult Result = RConExTryExtractPacket(RecvBuffer, Packet);

		if (Result == ERConExExtractResult::NeedMoreData)
		{
			break;
		}

		if (Result == ERConExExtractResult::Oversized)
		{
			UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Oversized packet received, closing connection"));
			CloseConnection();
			return;
		}

		HandlePacket(Packet);

		// HandlePacket may have closed the connection (e.g. failed auth).
		if (!ClientSocket)
		{
			return;
		}
	}
}

void FRConExServer::HandlePacket(const FRConExPacket& Packet)
{
	switch (Packet.Type)
	{
	case RConExPacketType::Auth:
		// Valve's servers answer a login with an empty SERVERDATA_RESPONSE_VALUE first, then the AUTH_RESPONSE.
		SendPacket(Packet.RequestId, RConExPacketType::ResponseValue, TEXT(""));
		if (Packet.Body == Password)
		{
			bAuthenticated = true;
			SendPacket(Packet.RequestId, RConExPacketType::AuthResponse, TEXT(""));
			UE_LOG(LogRConEx, Log, TEXT("[RConEx] Client authenticated"));
		}
		else
		{
			SendPacket(-1, RConExPacketType::AuthResponse, TEXT(""));
			UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Authentication failed, closing connection"));
			CloseConnection();
		}
		break;

	case RConExPacketType::ExecCommand:
		if (!bAuthenticated)
		{
			UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Command received before authentication, closing connection"));
			CloseConnection();
			break;
		}

		UE_LOG(LogRConEx, Log, TEXT("[RConEx] Executing command: %s"), *Packet.Body);
		SendResponse(Packet.RequestId, ExecuteCommand(Packet.Body));
		break;

	case RConExPacketType::ResponseValue:
		// Clients send an empty SERVERDATA_RESPONSE_VALUE after a command to find where its reply ends: requests are
		// answered in order, so echoing it back marks the end.
		if (!bAuthenticated)
		{
			UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Request received before authentication, closing connection"));
			CloseConnection();
			break;
		}

		SendPacket(Packet.RequestId, RConExPacketType::ResponseValue, TEXT(""));
		break;

	default:
		UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Unknown packet type %d, ignoring"), Packet.Type);
		break;
	}
}

void FRConExServer::SendPacket(int32 RequestId, int32 Type, const FString& Body)
{
	QueueSend(RConExEncodePacket(RequestId, Type, Body));
}

void FRConExServer::SendResponse(int32 RequestId, const FString& Body)
{
	QueueSend(RConExEncodeResponse(RequestId, Body));
}

void FRConExServer::QueueSend(const TArray<uint8>& Data)
{
	if (!ClientSocket)
	{
		return;
	}

	SendBuffer.Append(Data);
	if (SendBuffer.Num() > RConExMaxPendingSendSize)
	{
		UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Client is not reading its replies, closing connection"));
		CloseConnection();
		return;
	}

	FlushSendBuffer();
}

void FRConExServer::FlushSendBuffer()
{
	while (ClientSocket && SendBuffer.Num() > 0)
	{
		int32 BytesSent = 0;
		if (!ClientSocket->Send(SendBuffer.GetData(), SendBuffer.Num(), BytesSent))
		{
			// The socket is non-blocking: when its send buffer is full, the rest goes out on a later tick.
			if (ISocketSubsystem::Get()->GetLastErrorCode() != SE_EWOULDBLOCK)
			{
				UE_LOG(LogRConEx, Log, TEXT("[RConEx] Client disconnected"));
				CloseConnection();
			}
			return;
		}

		if (BytesSent <= 0)
		{
			return;
		}

		RConExRemoveFront(SendBuffer, BytesSent);
	}
}

FString FRConExServer::ExecuteCommand(const FString& Command)
{
	if (!GEngine)
	{
		return TEXT("No engine available to execute command");
	}

	UWorld* World = FindGameWorld();
	if (!World)
	{
		return TEXT("No world available to execute command");
	}

	// Commands report results either through the Ar parameter of Exec or via UE_LOG.
	// The capture is passed as Ar and also registered with GLog, so both kinds of
	// output end up in the response. Exec runs synchronously on this thread, and the
	// capture ignores other threads, which keeps unrelated log lines out of the reply.
	// It is removed from GLog before it goes out of scope.
	FRConExOutputCapture Capture;
	if (GLog)
	{
		GLog->AddOutputDevice(&Capture);
	}

	GEngine->Exec(World, *Command, Capture);

	if (GLog)
	{
		GLog->RemoveOutputDevice(&Capture);
	}

	return MoveTemp(Capture.Output);
}

UWorld* FRConExServer::FindGameWorld()
{
	if (!GEngine)
	{
		return nullptr;
	}

	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		if (Context.World() && (Context.WorldType == EWorldType::Game || Context.WorldType == EWorldType::PIE))
		{
			return Context.World();
		}
	}

	return nullptr;
}

void FRConExServer::CloseConnection()
{
	if (ClientSocket)
	{
		ClientSocket->Close();
		ISocketSubsystem::Get()->DestroySocket(ClientSocket);
		ClientSocket = nullptr;
	}

	RecvBuffer.Reset();
	SendBuffer.Reset();
	bAuthenticated = false;
}
