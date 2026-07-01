#pragma once

#include "CoreMinimal.h"

// Wire values from the Source RCON protocol spec.
namespace RConExPacketType
{
	// SERVERDATA_RESPONSE_VALUE
	constexpr int32 ResponseValue = 0;
	// SERVERDATA_EXECCOMMAND (client->server) and SERVERDATA_AUTH_RESPONSE (server->client)
	// share the same wire value per the Source RCON spec; which one applies depends on direction.
	constexpr int32 ExecCommand = 2;
	constexpr int32 AuthResponse = 2;
	// SERVERDATA_AUTH
	constexpr int32 Auth = 3;
}

// Header is RequestID(int32) + Type(int32); body and its two NUL terminators follow.
constexpr int32 RConExPacketHeaderSize = sizeof(int32) * 2;
constexpr int32 RConExMaxBodySize = 4096;
constexpr int32 RConExMaxPacketSize = RConExPacketHeaderSize + RConExMaxBodySize + 2;

struct FRConExPacket
{
	int32 RequestId = 0;
	int32 Type = 0;
	FString Body;
};

enum class ERConExExtractResult : uint8
{
	NeedMoreData,
	Success,
	Oversized
};

// Builds a complete wire packet (Size prefix + ID + Type + Body + two NUL terminators).
TArray<uint8> RConExEncodePacket(int32 RequestId, int32 Type, const FString& Body);

// Attempts to extract one complete packet from the front of InOutBuffer. On Success, the
// consumed bytes are removed from InOutBuffer; on NeedMoreData/Oversized, InOutBuffer is untouched.
ERConExExtractResult RConExTryExtractPacket(TArray<uint8>& InOutBuffer, FRConExPacket& OutPacket);
