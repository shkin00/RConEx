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

// Valve's limit for the Size field. Responses are split to stay within it; incoming packets are checked against the
// slightly larger RConExMaxPacketSize.
constexpr int32 RConExMaxResponseSize = 4096;
constexpr int32 RConExMaxResponseBodySize = RConExMaxResponseSize - RConExPacketHeaderSize - 2;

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

// Same, for a body that is already UTF-8.
TArray<uint8> RConExEncodePacket(int32 RequestId, int32 Type, const uint8* Body, int32 BodyLen);

// Builds the SERVERDATA_RESPONSE_VALUE packets for a reply. A body too long for one packet is split into several with
// the same RequestId, each within RConExMaxResponseSize and never inside a UTF-8 character. An empty body gives one
// empty packet.
TArray<uint8> RConExEncodeResponse(int32 RequestId, const FString& Body);

// Removes Count bytes from the front of Buffer, keeping its allocation.
void RConExRemoveFront(TArray<uint8>& Buffer, int32 Count);

// Attempts to extract one complete packet from the front of InOutBuffer. On Success, the
// consumed bytes are removed from InOutBuffer; on NeedMoreData/Oversized, InOutBuffer is untouched.
ERConExExtractResult RConExTryExtractPacket(TArray<uint8>& InOutBuffer, FRConExPacket& OutPacket);
