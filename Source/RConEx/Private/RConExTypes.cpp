#include "RConExTypes.h"

#include "Misc/EngineVersionComparison.h"

TArray<uint8> RConExEncodePacket(int32 RequestId, int32 Type, const FString& Body)
{
	FTCHARToUTF8 Converter(*Body);
	return RConExEncodePacket(RequestId, Type, reinterpret_cast<const uint8*>(Converter.Get()), Converter.Length());
}

TArray<uint8> RConExEncodePacket(int32 RequestId, int32 Type, const uint8* Body, int32 BodyLen)
{
	// PayloadSize covers everything after the Size field itself: ID + Type + Body + two NUL terminators.
	const int32 PayloadSize = RConExPacketHeaderSize + BodyLen + 2;

	TArray<uint8> Packet;
	Packet.SetNumUninitialized(sizeof(int32) + PayloadSize);

	uint8* Cursor = Packet.GetData();
	FMemory::Memcpy(Cursor, &PayloadSize, sizeof(int32));
	Cursor += sizeof(int32);
	FMemory::Memcpy(Cursor, &RequestId, sizeof(int32));
	Cursor += sizeof(int32);
	FMemory::Memcpy(Cursor, &Type, sizeof(int32));
	Cursor += sizeof(int32);

	if (BodyLen > 0)
	{
		FMemory::Memcpy(Cursor, Body, BodyLen);
		Cursor += BodyLen;
	}

	*Cursor++ = 0; // Body NUL terminator
	*Cursor++ = 0; // Empty string NUL terminator

	return Packet;
}

TArray<uint8> RConExEncodeResponse(int32 RequestId, const FString& Body)
{
	FTCHARToUTF8 Converter(*Body);
	const uint8* Utf8 = reinterpret_cast<const uint8*>(Converter.Get());
	const int32 Utf8Len = Converter.Length();

	TArray<uint8> Packets;
	int32 Offset = 0;
	do
	{
		int32 ChunkLen = FMath::Min(Utf8Len - Offset, RConExMaxResponseBodySize);

		// A UTF-8 continuation byte (10xxxxxx) can't start the next packet, so end this one before the character it
		// belongs to.
		while (Offset + ChunkLen < Utf8Len && ChunkLen > 1 && (Utf8[Offset + ChunkLen] & 0xC0) == 0x80)
		{
			--ChunkLen;
		}

		Packets.Append(RConExEncodePacket(RequestId, RConExPacketType::ResponseValue, Utf8 + Offset, ChunkLen));
		Offset += ChunkLen;
	}
	while (Offset < Utf8Len);

	return Packets;
}

ERConExExtractResult RConExTryExtractPacket(TArray<uint8>& InOutBuffer, FRConExPacket& OutPacket)
{
	if (InOutBuffer.Num() < (int32)sizeof(int32))
	{
		return ERConExExtractResult::NeedMoreData;
	}

	int32 PayloadSize = 0;
	FMemory::Memcpy(&PayloadSize, InOutBuffer.GetData(), sizeof(int32));

	// A valid payload must at least contain ID + Type + both NUL terminators.
	if (PayloadSize < RConExPacketHeaderSize + 2 || PayloadSize > RConExMaxPacketSize)
	{
		return ERConExExtractResult::Oversized;
	}

	const int32 TotalPacketSize = sizeof(int32) + PayloadSize;
	if (InOutBuffer.Num() < TotalPacketSize)
	{
		return ERConExExtractResult::NeedMoreData;
	}

	const uint8* Cursor = InOutBuffer.GetData() + sizeof(int32);

	int32 RequestId = 0;
	FMemory::Memcpy(&RequestId, Cursor, sizeof(int32));
	Cursor += sizeof(int32);

	int32 Type = 0;
	FMemory::Memcpy(&Type, Cursor, sizeof(int32));
	Cursor += sizeof(int32);

	const int32 BodyLen = PayloadSize - RConExPacketHeaderSize - 2;

	FString Body;
	if (BodyLen > 0)
	{
		TArray<ANSICHAR> Ansi;
		Ansi.SetNumUninitialized(BodyLen + 1);
		FMemory::Memcpy(Ansi.GetData(), Cursor, BodyLen);
		Ansi[BodyLen] = '\0';
		Body = UTF8_TO_TCHAR(Ansi.GetData());
	}

	OutPacket.RequestId = RequestId;
	OutPacket.Type = Type;
	OutPacket.Body = Body;

	RConExRemoveFront(InOutBuffer, TotalPacketSize);

	return ERConExExtractResult::Success;
}

void RConExRemoveFront(TArray<uint8>& Buffer, int32 Count)
{
	// UE 5.4 replaced the bAllowShrinking bool with EAllowShrinking.
#if UE_VERSION_OLDER_THAN(5, 4, 0)
	Buffer.RemoveAt(0, Count, false);
#else
	Buffer.RemoveAt(0, Count, EAllowShrinking::No);
#endif
}
