#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Misc/EngineVersionComparison.h"
#include "RConExTypes.h"

class FSocket;
class UWorld;

// UE 5.0 replaced FTicker with the thread-safe FTSTicker, whose handle has its own type.
#if UE_VERSION_OLDER_THAN(5, 0, 0)
using FRConExTicker = FTicker;
using FRConExTickerHandle = FDelegateHandle;
#else
using FRConExTicker = FTSTicker;
using FRConExTickerHandle = FTSTicker::FDelegateHandle;
#endif

// Owns a single non-blocking TCP listener implementing the Source RCON binary protocol.
// Polled from the core ticker each frame; only one client connection is allowed at a time.
class FRConExServer
{
public:
	FRConExServer();
	~FRConExServer();

	void StartListening(int32 Port, const FString& InPassword);
	void StopListening();

private:
	bool Tick(float DeltaTime);

	void AcceptNewConnection();
	void PollActiveConnection();
	void HandlePacket(const FRConExPacket& Packet);
	void SendPacket(int32 RequestId, int32 Type, const FString& Body);
	// Runs Command through GEngine->Exec on the game world and returns the captured output.
	FString ExecuteCommand(const FString& Command);
	static UWorld* FindGameWorld();
	void CloseConnection();

	FSocket* ListenSocket = nullptr;
	FSocket* ClientSocket = nullptr;
	TArray<uint8> RecvBuffer;
	bool bAuthenticated = false;

	FString Password;
	FRConExTickerHandle TickerHandle;
};
