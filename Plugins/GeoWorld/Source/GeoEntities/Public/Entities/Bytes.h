// =============================================================================
//  Bytes.h -- Leggere e scrivere numeri nei due ordini dei byte.
//  STRATO: C++ PURO.
//
//  I protocolli di rete (CIGI, DIS) mandano numeri di 2, 4, 8 byte, interi e
//  IEEE 754, big-endian (DIS sempre, CIGI se l'host lo e') o little-endian.
//  Si leggono e si scrivono byte per byte: il risultato non dipende dalla
//  macchina su cui gira il codice.
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace GeoWorld::Entities
{
	class FByteReader
	{
	public:
		FByteReader(const uint8_t* InData, bool bInBigEndian) : Data(InData), bBigEndian(bInBigEndian) {}
		uint8_t U8(size_t At) const { return Data[At]; }
		int8_t S8(size_t At) const { return static_cast<int8_t>(Data[At]); }
		uint16_t U16(size_t At) const { return static_cast<uint16_t>(Bytes(At, 2)); }
		uint32_t U32(size_t At) const { return static_cast<uint32_t>(Bytes(At, 4)); }
		float F32(size_t At) const
		{
			const uint32_t Bits = U32(At);
			float Value;
			std::memcpy(&Value, &Bits, sizeof(Value));
			return Value;
		}
		double F64(size_t At) const
		{
			const uint64_t Bits = Bytes(At, 8);
			double Value;
			std::memcpy(&Value, &Bits, sizeof(Value));
			return Value;
		}
		bool Bit(size_t At, int Index) const { return ((Data[At] >> Index) & 1u) != 0; }
		uint8_t Bits(size_t At, int First, int Count) const { return static_cast<uint8_t>((Data[At] >> First) & ((1u << Count) - 1u)); }

	private:
		uint64_t Bytes(size_t At, int Count) const
		{
			uint64_t Value = 0;
			for (int I = 0; I < Count; ++I)
			{
				const uint64_t Byte = Data[At + static_cast<size_t>(bBigEndian ? I : Count - 1 - I)];
				Value = (Value << 8) | Byte;
			}
			return Value;
		}
		const uint8_t* Data;
		bool bBigEndian;
	};

	/** Scrive little-endian (CIGI di serie) o big-endian (DIS, e gli host CIGI che lo sono). */
	class FByteWriter
	{
	public:
		explicit FByteWriter(std::vector<uint8_t>& InOut, bool bInBigEndian = false) : Out(InOut), bBigEndian(bInBigEndian) {}
		/** Apre un pacchetto: il numero, la lunghezza, e il resto a zero. Ritorna dove comincia. */
		size_t Begin(uint8_t Opcode, uint8_t Length)
		{
			const size_t Start = Out.size();
			Out.resize(Start + Length, 0);
			Out[Start] = Opcode;
			Out[Start + 1] = Length;
			return Start;
		}
		void U8(size_t At, uint8_t V) { Out[At] = V; }
		void U16(size_t At, uint16_t V) { Bytes(At, V, 2); }
		void U32(size_t At, uint32_t V) { Bytes(At, V, 4); }
		void F32(size_t At, float V) { uint32_t B; std::memcpy(&B, &V, 4); Bytes(At, B, 4); }
		void F64(size_t At, double V) { uint64_t B; std::memcpy(&B, &V, 8); Bytes(At, B, 8); }
		void Bit(size_t At, int Index, bool bOn) { if (bOn) { Out[At] = static_cast<uint8_t>(Out[At] | (1u << Index)); } }
		void Bits(size_t At, int First, uint8_t Value) { Out[At] = static_cast<uint8_t>(Out[At] | (Value << First)); }

	private:
		void Bytes(size_t At, uint64_t V, int Count)
		{
			for (int I = 0; I < Count; ++I)
			{
				const int Shift = 8 * (bBigEndian ? Count - 1 - I : I);
				Out[At + static_cast<size_t>(I)] = static_cast<uint8_t>((V >> Shift) & 0xFF);
			}
		}
		std::vector<uint8_t>& Out;
		bool bBigEndian;
	};
}
