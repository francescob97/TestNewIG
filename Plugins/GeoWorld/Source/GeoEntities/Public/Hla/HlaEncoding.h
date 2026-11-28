// =============================================================================
//  HlaEncoding.h -- La codifica dei dati di HLA (IEEE 1516.2). STRATO: C++ PURO.
//
//  In HLA i valori degli attributi viaggiano come byte, e il FOM dice come
//  leggerli. I tipi di base che servono all'RPR-FOM sono interi e virgole
//  mobili BIG-ENDIAN (HLAinteger16BE, HLAfloat32BE, HLAfloat64BE...) e
//  HLAoctet; poi i composti:
//
//   - HLAfixedRecord: i campi uno dopo l'altro, MA ognuno comincia a un
//     multiplo del suo "confine" (1, 2, 4, 8 byte): fra un campo e l'altro
//     ci possono essere byte di imbottitura (zeri). Un double dopo un byte
//     comincia 7 byte dopo;
//   - HLAvariantRecord: il discriminante, l'imbottitura fino al confine
//     dell'alternativa, l'alternativa;
//   - HLAvariableArray: il numero degli elementi (HLAinteger32BE), poi gli
//     elementi, ognuno al suo confine;
//   - HLAunicodeString: un HLAvariableArray di caratteri UTF-16 big-endian.
//
//  Gli allineamenti si contano dall'inizio del valore dell'attributo.
//
//  ATTENZIONE: questa codifica e' scritta dalla norma e provata solo con i
//  byte scritti a mano dai test. Non c'e' stato un RTI vero, ne' un'altra
//  implementazione con cui confrontarla (per DIS c'era open-dis): la prima
//  federazione vera e' la prova che manca (docs/hla-verifica.md).
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace GeoWorld::Hla
{
	/** Legge un valore codificato; un errore (byte che mancano) resta, e Ok() lo dice. */
	class FDecoder
	{
	public:
		FDecoder(const uint8_t* InData, size_t InSize) : Data(InData), Size(InSize) {}

		bool Ok() const { return !bFailed; }
		size_t Position() const { return Pos; }
		size_t Remaining() const { return Pos <= Size ? Size - Pos : 0; }

		/** Salta l'imbottitura fino a un multiplo di Boundary. */
		void Align(size_t Boundary)
		{
			if (Boundary > 1) { Pos = (Pos + Boundary - 1) / Boundary * Boundary; }
		}

		uint8_t Octet() { return Need(1) ? Data[Pos++] : 0; }
		uint16_t U16() { Align(2); return static_cast<uint16_t>(Bytes(2)); }
		uint32_t U32() { Align(4); return static_cast<uint32_t>(Bytes(4)); }
		int32_t I32() { return static_cast<int32_t>(U32()); }
		uint64_t U64() { Align(8); return Bytes(8); }
		float F32()
		{
			const uint32_t Bits = U32();
			float Value;
			std::memcpy(&Value, &Bits, sizeof(Value));
			return Value;
		}
		double F64()
		{
			const uint64_t Bits = U64();
			double Value;
			std::memcpy(&Value, &Bits, sizeof(Value));
			return Value;
		}

		/** HLAunicodeString -> UTF-8 (i caratteri del piano base; le coppie surrogate diventano '?'). */
		std::string UnicodeString()
		{
			const int32_t Count = I32();
			std::string Out;
			if (Count < 0 || static_cast<size_t>(Count) * 2 > Remaining()) { bFailed = true; return Out; }
			for (int32_t I = 0; I < Count; ++I)
			{
				const uint16_t C = U16();
				if (C < 0x80) { Out.push_back(static_cast<char>(C)); }
				else if (C < 0x800) { Out.push_back(static_cast<char>(0xC0 | (C >> 6))); Out.push_back(static_cast<char>(0x80 | (C & 0x3F))); }
				else if (C >= 0xD800 && C <= 0xDFFF) { Out.push_back('?'); }
				else
				{
					Out.push_back(static_cast<char>(0xE0 | (C >> 12)));
					Out.push_back(static_cast<char>(0x80 | ((C >> 6) & 0x3F)));
					Out.push_back(static_cast<char>(0x80 | (C & 0x3F)));
				}
			}
			return Out;
		}

	private:
		bool Need(size_t Count)
		{
			if (bFailed || Pos + Count > Size) { bFailed = true; return false; }
			return true;
		}
		uint64_t Bytes(size_t Count)
		{
			if (!Need(Count)) { return 0; }
			uint64_t Value = 0;
			for (size_t I = 0; I < Count; ++I) { Value = (Value << 8) | Data[Pos + I]; }
			Pos += Count;
			return Value;
		}

		const uint8_t* Data;
		size_t Size;
		size_t Pos = 0;
		bool bFailed = false;
	};

	/** Scrive un valore codificato in fondo a Out (l'allineamento si conta da dove comincia). */
	class FEncoder
	{
	public:
		explicit FEncoder(std::vector<uint8_t>& InOut) : Out(InOut), Base(InOut.size()) {}

		size_t Position() const { return Out.size() - Base; }
		void Align(size_t Boundary)
		{
			if (Boundary > 1) { while (Position() % Boundary != 0) { Out.push_back(0); } }
		}
		void Octet(uint8_t V) { Out.push_back(V); }
		void U16(uint16_t V) { Align(2); Bytes(V, 2); }
		void U32(uint32_t V) { Align(4); Bytes(V, 4); }
		void I32(int32_t V) { U32(static_cast<uint32_t>(V)); }
		void U64(uint64_t V) { Align(8); Bytes(V, 8); }
		void F32(float V) { uint32_t B; std::memcpy(&B, &V, 4); U32(B); }
		void F64(double V) { uint64_t B; std::memcpy(&B, &V, 8); U64(B); }

		/** UTF-8 (ASCII e piano base) -> HLAunicodeString. */
		void UnicodeString(const std::string& Text)
		{
			std::vector<uint16_t> Units;
			for (size_t I = 0; I < Text.size();)
			{
				const uint8_t C = static_cast<uint8_t>(Text[I]);
				if (C < 0x80) { Units.push_back(C); I += 1; }
				else if ((C & 0xE0) == 0xC0 && I + 1 < Text.size()) { Units.push_back(static_cast<uint16_t>(((C & 0x1F) << 6) | (Text[I + 1] & 0x3F))); I += 2; }
				else if ((C & 0xF0) == 0xE0 && I + 2 < Text.size())
				{
					Units.push_back(static_cast<uint16_t>(((C & 0x0F) << 12) | ((Text[I + 1] & 0x3F) << 6) | (Text[I + 2] & 0x3F)));
					I += 3;
				}
				else { Units.push_back('?'); I += 1; }
			}
			I32(static_cast<int32_t>(Units.size()));
			for (uint16_t U : Units) { U16(U); }
		}

	private:
		void Bytes(uint64_t V, int Count)
		{
			for (int I = Count - 1; I >= 0; --I) { Out.push_back(static_cast<uint8_t>((V >> (8 * I)) & 0xFF)); }
		}

		std::vector<uint8_t>& Out;
		size_t Base;
	};
}
