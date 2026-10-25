#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "RConExTypes.h"

class FSocket;
class UWorld;

// Owns a single non-blocking TCP listener implementing the Source RCON binary protocol.
// Polled from FTicker each frame; only one client connection is allowed at a time.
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
	FDelegateHandle TickerHandle;
};
