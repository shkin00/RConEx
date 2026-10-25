#include "RConExTypes.h"

#include "Misc/EngineVersionComparison.h"

TArray<uint8> RConExEncodePacket(int32 RequestId, int32 Type, const FString& Body)
{
	FTCHARToUTF8 Converter(*Body);
	const int32 BodyLen = Converter.Length();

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
		FMemory::Memcpy(Cursor, Converter.Get(), BodyLen);
		Cursor += BodyLen;
	}

	*Cursor++ = 0; // Body NUL terminator
	*Cursor++ = 0; // Empty string NUL terminator

	return Packet;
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

	// UE 5.4 replaced the bAllowShrinking bool with EAllowShrinking.
#if UE_VERSION_OLDER_THAN(5, 4, 0)
	InOutBuffer.RemoveAt(0, TotalPacketSize, false);
#else
	InOutBuffer.RemoveAt(0, TotalPacketSize, EAllowShrinking::No);
#endif

	return ERConExExtractResult::Success;
}
