#include "RConExServer.h"
#include "RConExLog.h"

#include "Common/TcpSocketBuilder.h"
#include "Engine/Engine.h"
#include "HAL/PlatformTLS.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Sockets.h"
#include "SocketSubsystem.h"

namespace
{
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

	if (ClientSocket->GetConnectionState() == ESocketConnectionState::SCS_ConnectionError)
	{
		UE_LOG(LogRConEx, Log, TEXT("[RConEx] Client disconnected"));
		CloseConnection();
		return;
	}

	uint32 PendingDataSize = 0;
	while (ClientSocket->HasPendingData(PendingDataSize) && PendingDataSize > 0)
	{
		const int32 Offset = RecvBuffer.Num();
		RecvBuffer.SetNumUninitialized(Offset + PendingDataSize);

		int32 BytesRead = 0;
		if (!ClientSocket->Recv(RecvBuffer.GetData() + Offset, PendingDataSize, BytesRead) || BytesRead <= 0)
		{
			RecvBuffer.SetNum(Offset);
			UE_LOG(LogRConEx, Log, TEXT("[RConEx] Client disconnected"));
			CloseConnection();
			return;
		}

		RecvBuffer.SetNum(Offset + BytesRead);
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
		SendPacket(Packet.RequestId, RConExPacketType::ResponseValue, ExecuteCommand(Packet.Body));
		break;

	default:
		UE_LOG(LogRConEx, Warning, TEXT("[RConEx] Unknown packet type %d, ignoring"), Packet.Type);
		break;
	}
}

void FRConExServer::SendPacket(int32 RequestId, int32 Type, const FString& Body)
{
	if (!ClientSocket)
	{
		return;
	}

	const TArray<uint8> Encoded = RConExEncodePacket(RequestId, Type, Body);

	int32 BytesSent = 0;
	ClientSocket->Send(Encoded.GetData(), Encoded.Num(), BytesSent);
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
	bAuthenticated = false;
}
