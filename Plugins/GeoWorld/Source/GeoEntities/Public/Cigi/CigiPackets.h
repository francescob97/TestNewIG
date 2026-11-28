// =============================================================================
//  CigiPackets.h -- I pacchetti di CIGI 3.3, letti e scritti. STRATO: C++ PURO.
//
//  CIGI (Common Image Generator Interface, SISO-STD-013) e' il modo in cui un
//  simulatore (l'HOST) parla con un generatore di immagini (l'IG, noi): a
//  ogni frame l'host manda un messaggio UDP fatto di pacchetti (IG Control
//  per primo, poi le entita', le articolazioni, il cielo, il meteo, le viste,
//  le domande), e l'IG risponde con un messaggio che comincia con Start of
//  Frame e porta le risposte (le quote, le linee di vista, le collisioni).
//
//  Ogni pacchetto comincia con due byte: il NUMERO (opcode) e la LUNGHEZZA.
//  Uno che non conosciamo si salta con la sua lunghezza: un host che manda
//  pacchetti in piu' non ci confonde.
//
//  L'ORDINE DEI BYTE e' quello di chi manda: IG Control (e Start of Frame)
//  portano nei byte 6-7 il numero magico 0x8000; se arriva come 80 00 i
//  numeri sono big-endian, se 00 80 little-endian. Si legge byte per byte,
//  quindi va bene su qualsiasi macchina. Noi scriviamo little-endian (con il
//  numero magico: l'host si regola).
//
//  I CAMPI A BIT: il bit 0 e' il meno significativo del byte.
//
//  Le misure dei pacchetti sono quelle della ICD di CIGI 3.3; i test
//  scrivono e rileggono ogni pacchetto, e il generatore Python
//  (geoworld demo-cigi) li scrive per conto suo: due scritture indipendenti
//  della stessa tabella. La prova vera e' con un host vero.
// =============================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace GeoWorld::Cigi
{
	constexpr uint16_t MagicNumber = 0x8000;

	namespace Op
	{
		constexpr uint8_t IgControl = 1, EntityControl = 2, ConformalClampedEntity = 3, ComponentControl = 4, ShortComponentControl = 5,
			ArticulatedPart = 6, ShortArticulatedPart = 7, RateControl = 8, CelestialSphere = 9, Atmosphere = 10, WeatherControl = 12,
			ViewControl = 16, ViewDefinition = 21, CollisionSegment = 22, HatHotRequest = 24, LosSegmentRequest = 25, LosVectorRequest = 26;
		constexpr uint8_t StartOfFrame = 101, HatHotResponse = 102, HatHotExtendedResponse = 103, LosResponse = 104, LosExtendedResponse = 105,
			CollisionSegmentNotification = 113;
	}

	/** Le lunghezze dei pacchetti (byte). */
	namespace Size
	{
		constexpr uint8_t IgControl = 24, EntityControl = 48, ConformalClampedEntity = 24, ComponentControl = 32, ShortComponentControl = 16,
			ArticulatedPart = 32, ShortArticulatedPart = 16, RateControl = 32, CelestialSphere = 16, Atmosphere = 32, WeatherControl = 56,
			ViewControl = 32, ViewDefinition = 32, CollisionSegment = 40, HatHotRequest = 32, LosSegmentRequest = 64, LosVectorRequest = 56;
		constexpr uint8_t StartOfFrame = 24, HatHotResponse = 16, HatHotExtendedResponse = 40, LosResponse = 16, LosExtendedResponse = 56,
			CollisionSegmentNotification = 16;
	}

	// =========================================================================
	//  Leggere e scrivere i numeri
	// =========================================================================

	class FReader
	{
	public:
		FReader(const uint8_t* InData, bool bInBigEndian) : Data(InData), bBigEndian(bInBigEndian) {}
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

	/** Scrive little-endian (o big-endian, per i test dell'ordine dei byte). */
	class FWriter
	{
	public:
		explicit FWriter(std::vector<uint8_t>& InOut, bool bInBigEndian = false) : Out(InOut), bBigEndian(bInBigEndian) {}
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

	// =========================================================================
	//  I pacchetti (i campi che usiamo)
	// =========================================================================

	struct FIgControl
	{
		uint8_t Major = 3, Minor = 3;
		int8_t Database = 0;
		/** 0 standby, 1 operate, 2 debug, 3 offline. */
		uint8_t Mode = 1;
		bool bTimestampValid = false;
		bool bExtrapolation = false;
		uint32_t HostFrame = 0, Timestamp = 0, LastIgFrame = 0;
	};

	struct FEntityControl
	{
		uint16_t Entity = 0;
		/** 0 inattiva (si nasconde), 1 attiva, 2 distrutta (si toglie). */
		uint8_t State = 1;
		bool bAttached = false;
		bool bCollision = false;
		/** 0 nessuno, 1 appoggiata al terreno, 2 appoggiata e girata come il terreno. */
		uint8_t Clamp = 0;
		/** L'IG puo' estrapolare questa entita' (vale insieme a quello di IG Control). */
		bool bExtrapolation = false;
		uint8_t Alpha = 255;
		uint16_t Type = 0;
		uint16_t Parent = 0;
		/** Gradi (locali: rispetto al nord e all'orizzonte; o alla madre se agganciata). */
		float Roll = 0, Pitch = 0, Yaw = 0;
		/** Gradi e metri sul MARE; agganciata: spostamento in metri negli assi della madre (avanti, destra, giu'). */
		double Lat = 0, Lon = 0, Alt = 0;
	};

	struct FConformalClamped
	{
		uint16_t Entity = 0;
		float Yaw = 0;
		double Lat = 0, Lon = 0;
	};

	struct FComponentControl
	{
		uint16_t Component = 0, Instance = 0;
		/** 0 entita', 1 vista, ... (le classi della ICD). */
		uint8_t Class = 0;
		uint8_t State = 0;
		uint32_t Data[6] = { 0, 0, 0, 0, 0, 0 };
	};

	struct FArticulatedPart
	{
		uint16_t Entity = 0;
		uint8_t Part = 0;
		bool bEnabled = true;
		bool bX = false, bY = false, bZ = false, bRoll = false, bPitch = false, bYaw = false;
		/** Metri (avanti, destra, giu') e gradi. */
		float X = 0, Y = 0, Z = 0, Roll = 0, Pitch = 0, Yaw = 0;
	};

	struct FShortArticulatedPart
	{
		uint16_t Entity = 0;
		uint8_t Part1 = 0, Part2 = 0;
		/** 0 niente, 1 X, 2 Y, 3 Z, 4 imbardata, 5 beccheggio, 6 rollio. */
		uint8_t Dof1 = 0, Dof2 = 0;
		bool bEnabled1 = true, bEnabled2 = true;
		float Value1 = 0, Value2 = 0;
	};

	struct FRateControl
	{
		uint16_t Entity = 0;
		uint8_t Part = 0;
		bool bPart = false;
		/** Gli assi delle velocita': falso il mondo (nord, est, giu') o la madre; vero quelli dell'entita'. */
		bool bLocal = false;
		/** Metri al secondo (avanti, destra, giu', o nord, est, giu') e gradi al secondo. */
		float XRate = 0, YRate = 0, ZRate = 0, RollRate = 0, PitchRate = 0, YawRate = 0;
	};

	struct FCelestialSphere
	{
		uint8_t Hour = 12, Minute = 0;
		bool bEphemeris = true, bSun = true, bMoon = true, bStars = true, bDateValid = false;
		/** MMDDYYYY, come la scrive la ICD (12312024). */
		uint32_t Date = 1012000;
		float StarIntensity = 100.0f;
	};

	struct FAtmosphere
	{
		bool bModel = false;
		uint8_t Humidity = 50;
		float AirTemperature = 15.0f, Visibility = 50000.0f, WindSpeed = 0.0f, VerticalWind = 0.0f, WindDirection = 0.0f, Pressure = 1013.25f;
	};

	struct FWeatherControl
	{
		uint16_t EntityOrRegion = 0;
		/** 0 nebbia al suolo, 1-3 nuvole, 4 pioggia, 5 neve, 6 nevischio, 7 grandine, 8 sabbia, 9 polvere. */
		uint8_t Layer = 0;
		uint8_t Humidity = 0;
		bool bEnabled = false, bScud = false, bRandomWinds = false, bRandomLightning = false;
		uint8_t CloudType = 0;
		/** 0 globale, 1 regionale, 2 di un'entita'. */
		uint8_t Scope = 0;
		/** 0..5. */
		uint8_t Severity = 0;
		float AirTemperature = 0, Visibility = 0, ScudFrequency = 0, Coverage = 0, Base = 0, Thickness = 0, Transition = 0,
			WindSpeed = 0, VerticalWind = 0, WindDirection = 0, Pressure = 0, Aerosol = 0;
	};

	struct FViewControl
	{
		uint16_t View = 0;
		uint8_t Group = 0;
		bool bX = false, bY = false, bZ = false, bRoll = false, bPitch = false, bYaw = false;
		uint16_t Entity = 0;
		float X = 0, Y = 0, Z = 0, Roll = 0, Pitch = 0, Yaw = 0;
	};

	struct FViewDefinition
	{
		uint16_t View = 0;
		uint8_t Group = 0;
		bool bNear = false, bFar = false, bLeft = false, bRight = false, bTop = false, bBottom = false;
		uint8_t Mirror = 0, Projection = 0, ViewType = 0;
		float Near = 0, Far = 0, Left = 0, Right = 0, Top = 0, Bottom = 0;
	};

	struct FCollisionSegment
	{
		uint16_t Entity = 0;
		uint8_t Segment = 0;
		bool bEnabled = false;
		/** Negli assi dell'entita' (avanti, destra, giu'), metri. */
		float X1 = 0, Y1 = 0, Z1 = 0, X2 = 0, Y2 = 0, Z2 = 0;
		uint32_t Mask = 0;
	};

	struct FHatHotRequest
	{
		uint16_t Id = 0;
		/** 0 HAT, 1 HOT, 2 tutti e due (risposta estesa). */
		uint8_t Type = 0;
		/** Le coordinate: geodetiche (falso) o spostamento dall'entita' (vero). */
		bool bEntityCoordinates = false;
		uint8_t UpdatePeriod = 0;
		uint16_t Entity = 0;
		double LatOrX = 0, LonOrY = 0, AltOrZ = 0;
	};

	struct FLosSegmentRequest
	{
		uint16_t Id = 0;
		bool bExtended = false;
		bool bSourceEntity = false, bDestinationEntity = false, bResponseEntity = false, bDestinationEntityValid = false;
		uint8_t Alpha = 0;
		uint16_t SourceEntity = 0;
		double Source[3] = { 0, 0, 0 }, Destination[3] = { 0, 0, 0 };
		uint32_t Mask = 0;
		uint8_t UpdatePeriod = 0;
		uint16_t DestinationEntity = 0;
	};

	struct FLosVectorRequest
	{
		uint16_t Id = 0;
		bool bExtended = false;
		bool bSourceEntity = false, bResponseEntity = false;
		uint8_t Alpha = 0;
		uint16_t SourceEntity = 0;
		float Azimuth = 0, Elevation = 0, MinRange = 0, MaxRange = 0;
		double Source[3] = { 0, 0, 0 };
		uint32_t Mask = 0;
		uint8_t UpdatePeriod = 0;
	};

	// --- Dall'IG all'host ----------------------------------------------------

	struct FStartOfFrame
	{
		uint8_t Major = 3, Minor = 3;
		int8_t Database = 0;
		uint8_t Status = 0;
		uint8_t Mode = 1;
		bool bTimestampValid = false;
		uint32_t IgFrame = 0, Timestamp = 0, LastHostFrame = 0;
	};

	struct FHatHotResponse
	{
		uint16_t Id = 0;
		bool bValid = false;
		/** Risposta semplice: 0 HAT, 1 HOT. Estesa: tutte e due, con il materiale e la normale. */
		bool bExtended = false;
		uint8_t Type = 0;
		uint8_t HostFrameLsn = 0;
		double Height = 0, Hat = 0, Hot = 0;
		uint32_t Material = 0;
		float NormalAzimuth = 0, NormalElevation = 0;
	};

	struct FLosResponse
	{
		uint16_t Id = 0;
		bool bValid = false, bEntityValid = false, bVisible = false, bRangeValid = false;
		bool bExtended = false;
		uint8_t HostFrameLsn = 0;
		uint8_t Count = 1;
		uint16_t Entity = 0;
		double Range = 0;
		double Point[3] = { 0, 0, 0 };
		uint8_t Rgba[4] = { 0, 0, 0, 0 };
		uint32_t Material = 0;
		float NormalAzimuth = 0, NormalElevation = 0;
	};

	struct FCollisionNotification
	{
		uint16_t Entity = 0;
		uint8_t Segment = 0;
		/** Falso: contro il terreno (o altro); vero: contro un'entita'. */
		bool bEntity = false;
		uint16_t Contacted = 0;
		uint32_t Material = 0;
		float Distance = 0;
	};

	/** Un messaggio letto: i pacchetti per tipo, nell'ordine in cui sono arrivati. */
	struct FMessage
	{
		bool bBigEndian = false;
		bool bHasIgControl = false;
		FIgControl IgControl;
		bool bHasStartOfFrame = false;
		FStartOfFrame StartOfFrame;
		std::vector<FEntityControl> Entities;
		std::vector<FConformalClamped> Conformal;
		std::vector<FComponentControl> Components;
		std::vector<FArticulatedPart> Parts;
		std::vector<FShortArticulatedPart> ShortParts;
		std::vector<FRateControl> Rates;
		bool bHasCelestial = false;
		FCelestialSphere Celestial;
		bool bHasAtmosphere = false;
		FAtmosphere Atmosphere;
		std::vector<FWeatherControl> Weather;
		std::vector<FViewControl> Views;
		std::vector<FViewDefinition> ViewDefinitions;
		std::vector<FCollisionSegment> Segments;
		std::vector<FHatHotRequest> HatHot;
		std::vector<FLosSegmentRequest> LosSegments;
		std::vector<FLosVectorRequest> LosVectors;
		std::vector<FHatHotResponse> HatHotResponses;
		std::vector<FLosResponse> LosResponses;
		std::vector<FCollisionNotification> Collisions;
		/** I pacchetti che non conosciamo (saltati con la loro lunghezza). */
		size_t Unknown = 0;
	};

	// =========================================================================
	//  Leggere
	// =========================================================================

	/**
	 * Legge un messaggio. Il primo pacchetto deve essere IG Control (dall'host)
	 * o Start of Frame (dall'IG): da li' l'ordine dei byte. False se il
	 * messaggio e' rotto (un pacchetto che esce dal messaggio, una lunghezza
	 * zero, una versione che non e' la 3).
	 */
	inline bool ParseMessage(const uint8_t* Data, size_t Length, FMessage& Out, std::string& Error)
	{
		Out = FMessage{};
		if (Length < 8) { Error = "messaggio troppo corto"; return false; }
		if (Data[0] != Op::IgControl && Data[0] != Op::StartOfFrame) { Error = "il primo pacchetto non e' IG Control"; return false; }
		if (Data[6] == 0x80 && Data[7] == 0x00) { Out.bBigEndian = true; }
		else if (Data[6] == 0x00 && Data[7] == 0x80) { Out.bBigEndian = false; }
		else { Error = "numero magico sbagliato (byte 6-7)"; return false; }
		if (Data[2] != 3) { Error = "versione " + std::to_string(Data[2]) + " (serve CIGI 3)"; return false; }
		size_t At = 0;
		while (At + 2 <= Length)
		{
			const uint8_t Code = Data[At], PacketSize = Data[At + 1];
			if (PacketSize < 2) { Error = "pacchetto di lunghezza " + std::to_string(PacketSize) + " a " + std::to_string(At); return false; }
			if (At + PacketSize > Length) { Error = "il pacchetto " + std::to_string(Code) + " esce dal messaggio"; return false; }
			const FReader R(Data + At, Out.bBigEndian);
			const auto Fits = [&](uint8_t Needed) { return PacketSize >= Needed; };
			switch (Code)
			{
			case Op::IgControl:
				if (!Fits(Size::IgControl)) { break; }
				Out.bHasIgControl = true;
				Out.IgControl.Major = R.U8(2);
				Out.IgControl.Database = R.S8(3);
				Out.IgControl.Mode = R.Bits(4, 0, 2);
				Out.IgControl.bTimestampValid = R.Bit(4, 2);
				Out.IgControl.bExtrapolation = R.Bit(4, 3);
				Out.IgControl.Minor = R.Bits(4, 4, 4);
				Out.IgControl.HostFrame = R.U32(8);
				Out.IgControl.Timestamp = R.U32(12);
				Out.IgControl.LastIgFrame = R.U32(16);
				break;
			case Op::StartOfFrame:
				if (!Fits(Size::StartOfFrame)) { break; }
				Out.bHasStartOfFrame = true;
				Out.StartOfFrame.Major = R.U8(2);
				Out.StartOfFrame.Database = R.S8(3);
				Out.StartOfFrame.Status = R.U8(4);
				Out.StartOfFrame.Mode = R.Bits(5, 0, 2);
				Out.StartOfFrame.bTimestampValid = R.Bit(5, 2);
				Out.StartOfFrame.Minor = R.Bits(5, 4, 4);
				Out.StartOfFrame.IgFrame = R.U32(8);
				Out.StartOfFrame.Timestamp = R.U32(12);
				Out.StartOfFrame.LastHostFrame = R.U32(16);
				break;
			case Op::EntityControl:
			{
				if (!Fits(Size::EntityControl)) { break; }
				FEntityControl E;
				E.Entity = R.U16(2);
				E.State = R.Bits(4, 0, 2);
				E.bAttached = R.Bit(4, 2);
				E.bCollision = R.Bit(4, 3);
				E.Clamp = R.Bits(4, 5, 2);
				E.bExtrapolation = R.Bit(5, 5);
				E.Alpha = R.U8(6);
				E.Type = R.U16(8);
				E.Parent = R.U16(10);
				E.Roll = R.F32(12);
				E.Pitch = R.F32(16);
				E.Yaw = R.F32(20);
				E.Lat = R.F64(24);
				E.Lon = R.F64(32);
				E.Alt = R.F64(40);
				Out.Entities.push_back(E);
				break;
			}
			case Op::ConformalClampedEntity:
			{
				if (!Fits(Size::ConformalClampedEntity)) { break; }
				FConformalClamped C;
				C.Entity = R.U16(2);
				C.Yaw = R.F32(4);
				C.Lat = R.F64(8);
				C.Lon = R.F64(16);
				Out.Conformal.push_back(C);
				break;
			}
			case Op::ComponentControl:
			case Op::ShortComponentControl:
			{
				const bool bShort = Code == Op::ShortComponentControl;
				if (!Fits(bShort ? Size::ShortComponentControl : Size::ComponentControl)) { break; }
				FComponentControl C;
				C.Component = R.U16(2);
				C.Instance = R.U16(4);
				C.Class = R.Bits(6, 0, 6);
				C.State = R.U8(7);
				for (int I = 0; I < (bShort ? 2 : 6); ++I) { C.Data[I] = R.U32(8 + 4 * static_cast<size_t>(I)); }
				Out.Components.push_back(C);
				break;
			}
			case Op::ArticulatedPart:
			{
				if (!Fits(Size::ArticulatedPart)) { break; }
				FArticulatedPart P;
				P.Entity = R.U16(2);
				P.Part = R.U8(4);
				P.bEnabled = R.Bit(5, 0);
				P.bX = R.Bit(5, 1); P.bY = R.Bit(5, 2); P.bZ = R.Bit(5, 3);
				P.bRoll = R.Bit(5, 4); P.bPitch = R.Bit(5, 5); P.bYaw = R.Bit(5, 6);
				P.X = R.F32(8); P.Y = R.F32(12); P.Z = R.F32(16);
				P.Roll = R.F32(20); P.Pitch = R.F32(24); P.Yaw = R.F32(28);
				Out.Parts.push_back(P);
				break;
			}
			case Op::ShortArticulatedPart:
			{
				if (!Fits(Size::ShortArticulatedPart)) { break; }
				FShortArticulatedPart P;
				P.Entity = R.U16(2);
				P.Part1 = R.U8(4);
				P.Part2 = R.U8(5);
				P.Dof1 = R.Bits(6, 0, 3);
				P.Dof2 = R.Bits(6, 3, 3);
				P.bEnabled1 = R.Bit(6, 6);
				P.bEnabled2 = R.Bit(6, 7);
				P.Value1 = R.F32(8);
				P.Value2 = R.F32(12);
				Out.ShortParts.push_back(P);
				break;
			}
			case Op::RateControl:
			{
				if (!Fits(Size::RateControl)) { break; }
				FRateControl Rc;
				Rc.Entity = R.U16(2);
				Rc.Part = R.U8(4);
				Rc.bPart = R.Bit(5, 0);
				Rc.bLocal = R.Bit(5, 1);
				Rc.XRate = R.F32(8); Rc.YRate = R.F32(12); Rc.ZRate = R.F32(16);
				Rc.RollRate = R.F32(20); Rc.PitchRate = R.F32(24); Rc.YawRate = R.F32(28);
				Out.Rates.push_back(Rc);
				break;
			}
			case Op::CelestialSphere:
				if (!Fits(Size::CelestialSphere)) { break; }
				Out.bHasCelestial = true;
				Out.Celestial.Hour = R.U8(2);
				Out.Celestial.Minute = R.U8(3);
				Out.Celestial.bEphemeris = R.Bit(4, 0);
				Out.Celestial.bSun = R.Bit(4, 1);
				Out.Celestial.bMoon = R.Bit(4, 2);
				Out.Celestial.bStars = R.Bit(4, 3);
				Out.Celestial.bDateValid = R.Bit(4, 4);
				Out.Celestial.Date = R.U32(8);
				Out.Celestial.StarIntensity = R.F32(12);
				break;
			case Op::Atmosphere:
				if (!Fits(Size::Atmosphere)) { break; }
				Out.bHasAtmosphere = true;
				Out.Atmosphere.bModel = R.Bit(2, 0);
				Out.Atmosphere.Humidity = R.U8(3);
				Out.Atmosphere.AirTemperature = R.F32(4);
				Out.Atmosphere.Visibility = R.F32(8);
				Out.Atmosphere.WindSpeed = R.F32(12);
				Out.Atmosphere.VerticalWind = R.F32(16);
				Out.Atmosphere.WindDirection = R.F32(20);
				Out.Atmosphere.Pressure = R.F32(24);
				break;
			case Op::WeatherControl:
			{
				if (!Fits(Size::WeatherControl)) { break; }
				FWeatherControl Layer;
				Layer.EntityOrRegion = R.U16(2);
				Layer.Layer = R.U8(4);
				Layer.Humidity = R.U8(5);
				Layer.bEnabled = R.Bit(6, 0);
				Layer.bScud = R.Bit(6, 1);
				Layer.bRandomWinds = R.Bit(6, 2);
				Layer.bRandomLightning = R.Bit(6, 3);
				Layer.CloudType = R.Bits(6, 4, 4);
				Layer.Scope = R.Bits(7, 0, 2);
				Layer.Severity = R.Bits(7, 2, 3);
				Layer.AirTemperature = R.F32(8);
				Layer.Visibility = R.F32(12);
				Layer.ScudFrequency = R.F32(16);
				Layer.Coverage = R.F32(20);
				Layer.Base = R.F32(24);
				Layer.Thickness = R.F32(28);
				Layer.Transition = R.F32(32);
				Layer.WindSpeed = R.F32(36);
				Layer.VerticalWind = R.F32(40);
				Layer.WindDirection = R.F32(44);
				Layer.Pressure = R.F32(48);
				Layer.Aerosol = R.F32(52);
				Out.Weather.push_back(Layer);
				break;
			}
			case Op::ViewControl:
			{
				if (!Fits(Size::ViewControl)) { break; }
				FViewControl V;
				V.View = R.U16(2);
				V.Group = R.U8(4);
				V.bX = R.Bit(5, 0); V.bY = R.Bit(5, 1); V.bZ = R.Bit(5, 2);
				V.bRoll = R.Bit(5, 3); V.bPitch = R.Bit(5, 4); V.bYaw = R.Bit(5, 5);
				V.Entity = R.U16(6);
				V.X = R.F32(8); V.Y = R.F32(12); V.Z = R.F32(16);
				V.Roll = R.F32(20); V.Pitch = R.F32(24); V.Yaw = R.F32(28);
				Out.Views.push_back(V);
				break;
			}
			case Op::ViewDefinition:
			{
				if (!Fits(Size::ViewDefinition)) { break; }
				FViewDefinition V;
				V.View = R.U16(2);
				V.Group = R.U8(4);
				V.bNear = R.Bit(5, 0); V.bFar = R.Bit(5, 1); V.bLeft = R.Bit(5, 2);
				V.bRight = R.Bit(5, 3); V.bTop = R.Bit(5, 4); V.bBottom = R.Bit(5, 5);
				V.Mirror = R.Bits(5, 6, 2);
				V.Projection = R.Bits(6, 3, 1);
				V.ViewType = R.Bits(6, 5, 3);
				V.Near = R.F32(8); V.Far = R.F32(12); V.Left = R.F32(16);
				V.Right = R.F32(20); V.Top = R.F32(24); V.Bottom = R.F32(28);
				Out.ViewDefinitions.push_back(V);
				break;
			}
			case Op::CollisionSegment:
			{
				if (!Fits(Size::CollisionSegment)) { break; }
				FCollisionSegment S;
				S.Entity = R.U16(2);
				S.Segment = R.U8(4);
				S.bEnabled = R.Bit(5, 0);
				S.X1 = R.F32(8); S.Y1 = R.F32(12); S.Z1 = R.F32(16);
				S.X2 = R.F32(20); S.Y2 = R.F32(24); S.Z2 = R.F32(28);
				S.Mask = R.U32(32);
				Out.Segments.push_back(S);
				break;
			}
			case Op::HatHotRequest:
			{
				if (!Fits(Size::HatHotRequest)) { break; }
				FHatHotRequest H;
				H.Id = R.U16(2);
				H.Type = R.Bits(4, 0, 2);
				H.bEntityCoordinates = R.Bit(4, 2);
				H.UpdatePeriod = R.U8(5);
				H.Entity = R.U16(6);
				H.LatOrX = R.F64(8);
				H.LonOrY = R.F64(16);
				H.AltOrZ = R.F64(24);
				Out.HatHot.push_back(H);
				break;
			}
			case Op::LosSegmentRequest:
			{
				if (!Fits(Size::LosSegmentRequest)) { break; }
				FLosSegmentRequest L;
				L.Id = R.U16(2);
				L.bExtended = R.Bit(4, 0);
				L.bSourceEntity = R.Bit(4, 1);
				L.bDestinationEntity = R.Bit(4, 2);
				L.bResponseEntity = R.Bit(4, 3);
				L.bDestinationEntityValid = R.Bit(4, 4);
				L.Alpha = R.U8(5);
				L.SourceEntity = R.U16(6);
				for (size_t I = 0; I < 3; ++I) { L.Source[I] = R.F64(8 + 8 * I); L.Destination[I] = R.F64(32 + 8 * I); }
				L.Mask = R.U32(56);
				L.UpdatePeriod = R.U8(60);
				L.DestinationEntity = R.U16(62);
				Out.LosSegments.push_back(L);
				break;
			}
			case Op::LosVectorRequest:
			{
				if (!Fits(Size::LosVectorRequest)) { break; }
				FLosVectorRequest L;
				L.Id = R.U16(2);
				L.bExtended = R.Bit(4, 0);
				L.bSourceEntity = R.Bit(4, 1);
				L.bResponseEntity = R.Bit(4, 2);
				L.Alpha = R.U8(5);
				L.SourceEntity = R.U16(6);
				L.Azimuth = R.F32(8);
				L.Elevation = R.F32(12);
				L.MinRange = R.F32(16);
				L.MaxRange = R.F32(20);
				for (size_t I = 0; I < 3; ++I) { L.Source[I] = R.F64(24 + 8 * I); }
				L.Mask = R.U32(48);
				L.UpdatePeriod = R.U8(52);
				Out.LosVectors.push_back(L);
				break;
			}
			case Op::HatHotResponse:
			{
				if (!Fits(Size::HatHotResponse)) { break; }
				FHatHotResponse H;
				H.Id = R.U16(2);
				H.bValid = R.Bit(4, 0);
				H.Type = R.Bits(4, 1, 1);
				H.HostFrameLsn = R.Bits(4, 4, 4);
				H.Height = R.F64(8);
				Out.HatHotResponses.push_back(H);
				break;
			}
			case Op::HatHotExtendedResponse:
			{
				if (!Fits(Size::HatHotExtendedResponse)) { break; }
				FHatHotResponse H;
				H.bExtended = true;
				H.Id = R.U16(2);
				H.bValid = R.Bit(4, 0);
				H.HostFrameLsn = R.Bits(4, 4, 4);
				H.Hat = R.F64(8);
				H.Hot = R.F64(16);
				H.Material = R.U32(24);
				H.NormalAzimuth = R.F32(28);
				H.NormalElevation = R.F32(32);
				Out.HatHotResponses.push_back(H);
				break;
			}
			case Op::LosResponse:
			{
				if (!Fits(Size::LosResponse)) { break; }
				FLosResponse L;
				L.Id = R.U16(2);
				L.bValid = R.Bit(4, 0);
				L.bEntityValid = R.Bit(4, 1);
				L.bVisible = R.Bit(4, 2);
				L.HostFrameLsn = R.Bits(4, 4, 4);
				L.Count = R.U8(5);
				L.Entity = R.U16(6);
				L.Range = R.F64(8);
				Out.LosResponses.push_back(L);
				break;
			}
			case Op::LosExtendedResponse:
			{
				if (!Fits(Size::LosExtendedResponse)) { break; }
				FLosResponse L;
				L.bExtended = true;
				L.Id = R.U16(2);
				L.bValid = R.Bit(4, 0);
				L.bEntityValid = R.Bit(4, 1);
				L.bRangeValid = R.Bit(4, 2);
				L.bVisible = R.Bit(4, 3);
				L.HostFrameLsn = R.Bits(4, 4, 4);
				L.Count = R.U8(5);
				L.Entity = R.U16(6);
				L.Range = R.F64(8);
				for (size_t I = 0; I < 3; ++I) { L.Point[I] = R.F64(16 + 8 * I); }
				for (size_t I = 0; I < 4; ++I) { L.Rgba[I] = R.U8(40 + I); }
				L.Material = R.U32(44);
				L.NormalAzimuth = R.F32(48);
				L.NormalElevation = R.F32(52);
				Out.LosResponses.push_back(L);
				break;
			}
			case Op::CollisionSegmentNotification:
			{
				if (!Fits(Size::CollisionSegmentNotification)) { break; }
				FCollisionNotification C;
				C.Entity = R.U16(2);
				C.Segment = R.U8(4);
				C.bEntity = R.Bit(5, 0);
				C.Contacted = R.U16(6);
				C.Material = R.U32(8);
				C.Distance = R.F32(12);
				Out.Collisions.push_back(C);
				break;
			}
			default:
				++Out.Unknown;
				break;
			}
			At += PacketSize;
		}
		return true;
	}

	// =========================================================================
	//  Scrivere: l'IG (noi) all'host
	// =========================================================================

	inline void WriteStartOfFrame(std::vector<uint8_t>& Out, const FStartOfFrame& S, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::StartOfFrame, Size::StartOfFrame);
		W.U8(P + 2, S.Major);
		W.U8(P + 3, static_cast<uint8_t>(S.Database));
		W.U8(P + 4, S.Status);
		W.Bits(P + 5, 0, static_cast<uint8_t>(S.Mode & 3));
		W.Bit(P + 5, 2, S.bTimestampValid);
		W.Bits(P + 5, 4, static_cast<uint8_t>(S.Minor & 15));
		W.U16(P + 6, MagicNumber);
		W.U32(P + 8, S.IgFrame);
		W.U32(P + 12, S.Timestamp);
		W.U32(P + 16, S.LastHostFrame);
	}

	inline void WriteHatHotResponse(std::vector<uint8_t>& Out, const FHatHotResponse& H, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		if (!H.bExtended)
		{
			const size_t P = W.Begin(Op::HatHotResponse, Size::HatHotResponse);
			W.U16(P + 2, H.Id);
			W.Bit(P + 4, 0, H.bValid);
			W.Bit(P + 4, 1, H.Type == 1);
			W.Bits(P + 4, 4, static_cast<uint8_t>(H.HostFrameLsn & 15));
			W.F64(P + 8, H.Height);
			return;
		}
		const size_t P = W.Begin(Op::HatHotExtendedResponse, Size::HatHotExtendedResponse);
		W.U16(P + 2, H.Id);
		W.Bit(P + 4, 0, H.bValid);
		W.Bits(P + 4, 4, static_cast<uint8_t>(H.HostFrameLsn & 15));
		W.F64(P + 8, H.Hat);
		W.F64(P + 16, H.Hot);
		W.U32(P + 24, H.Material);
		W.F32(P + 28, H.NormalAzimuth);
		W.F32(P + 32, H.NormalElevation);
	}

	inline void WriteLosResponse(std::vector<uint8_t>& Out, const FLosResponse& L, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		if (!L.bExtended)
		{
			const size_t P = W.Begin(Op::LosResponse, Size::LosResponse);
			W.U16(P + 2, L.Id);
			W.Bit(P + 4, 0, L.bValid);
			W.Bit(P + 4, 1, L.bEntityValid);
			W.Bit(P + 4, 2, L.bVisible);
			W.Bits(P + 4, 4, static_cast<uint8_t>(L.HostFrameLsn & 15));
			W.U8(P + 5, L.Count);
			W.U16(P + 6, L.Entity);
			W.F64(P + 8, L.Range);
			return;
		}
		const size_t P = W.Begin(Op::LosExtendedResponse, Size::LosExtendedResponse);
		W.U16(P + 2, L.Id);
		W.Bit(P + 4, 0, L.bValid);
		W.Bit(P + 4, 1, L.bEntityValid);
		W.Bit(P + 4, 2, L.bRangeValid);
		W.Bit(P + 4, 3, L.bVisible);
		W.Bits(P + 4, 4, static_cast<uint8_t>(L.HostFrameLsn & 15));
		W.U8(P + 5, L.Count);
		W.U16(P + 6, L.Entity);
		W.F64(P + 8, L.Range);
		for (size_t I = 0; I < 3; ++I) { W.F64(P + 16 + 8 * I, L.Point[I]); }
		for (size_t I = 0; I < 4; ++I) { W.U8(P + 40 + I, L.Rgba[I]); }
		W.U32(P + 44, L.Material);
		W.F32(P + 48, L.NormalAzimuth);
		W.F32(P + 52, L.NormalElevation);
	}

	inline void WriteCollisionNotification(std::vector<uint8_t>& Out, const FCollisionNotification& C, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::CollisionSegmentNotification, Size::CollisionSegmentNotification);
		W.U16(P + 2, C.Entity);
		W.U8(P + 4, C.Segment);
		W.Bit(P + 5, 0, C.bEntity);
		W.U16(P + 6, C.Contacted);
		W.U32(P + 8, C.Material);
		W.F32(P + 12, C.Distance);
	}

	// =========================================================================
	//  Scrivere: l'host all'IG (per i test e per provare senza un host vero)
	// =========================================================================

	inline void WriteIgControl(std::vector<uint8_t>& Out, const FIgControl& G, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::IgControl, Size::IgControl);
		W.U8(P + 2, G.Major);
		W.U8(P + 3, static_cast<uint8_t>(G.Database));
		W.Bits(P + 4, 0, static_cast<uint8_t>(G.Mode & 3));
		W.Bit(P + 4, 2, G.bTimestampValid);
		W.Bit(P + 4, 3, G.bExtrapolation);
		W.Bits(P + 4, 4, static_cast<uint8_t>(G.Minor & 15));
		W.U16(P + 6, MagicNumber);
		W.U32(P + 8, G.HostFrame);
		W.U32(P + 12, G.Timestamp);
		W.U32(P + 16, G.LastIgFrame);
	}

	inline void WriteEntityControl(std::vector<uint8_t>& Out, const FEntityControl& E, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::EntityControl, Size::EntityControl);
		W.U16(P + 2, E.Entity);
		W.Bits(P + 4, 0, static_cast<uint8_t>(E.State & 3));
		W.Bit(P + 4, 2, E.bAttached);
		W.Bit(P + 4, 3, E.bCollision);
		W.Bits(P + 4, 5, static_cast<uint8_t>(E.Clamp & 3));
		W.Bit(P + 5, 5, E.bExtrapolation);
		W.U8(P + 6, E.Alpha);
		W.U16(P + 8, E.Type);
		W.U16(P + 10, E.Parent);
		W.F32(P + 12, E.Roll);
		W.F32(P + 16, E.Pitch);
		W.F32(P + 20, E.Yaw);
		W.F64(P + 24, E.Lat);
		W.F64(P + 32, E.Lon);
		W.F64(P + 40, E.Alt);
	}

	inline void WriteComponentControl(std::vector<uint8_t>& Out, const FComponentControl& C, bool bShort = false, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(bShort ? Op::ShortComponentControl : Op::ComponentControl, bShort ? Size::ShortComponentControl : Size::ComponentControl);
		W.U16(P + 2, C.Component);
		W.U16(P + 4, C.Instance);
		W.Bits(P + 6, 0, static_cast<uint8_t>(C.Class & 63));
		W.U8(P + 7, C.State);
		for (int I = 0; I < (bShort ? 2 : 6); ++I) { W.U32(P + 8 + 4 * static_cast<size_t>(I), C.Data[I]); }
	}

	inline void WriteArticulatedPart(std::vector<uint8_t>& Out, const FArticulatedPart& A, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::ArticulatedPart, Size::ArticulatedPart);
		W.U16(P + 2, A.Entity);
		W.U8(P + 4, A.Part);
		W.Bit(P + 5, 0, A.bEnabled);
		W.Bit(P + 5, 1, A.bX); W.Bit(P + 5, 2, A.bY); W.Bit(P + 5, 3, A.bZ);
		W.Bit(P + 5, 4, A.bRoll); W.Bit(P + 5, 5, A.bPitch); W.Bit(P + 5, 6, A.bYaw);
		W.F32(P + 8, A.X); W.F32(P + 12, A.Y); W.F32(P + 16, A.Z);
		W.F32(P + 20, A.Roll); W.F32(P + 24, A.Pitch); W.F32(P + 28, A.Yaw);
	}

	inline void WriteShortArticulatedPart(std::vector<uint8_t>& Out, const FShortArticulatedPart& A, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::ShortArticulatedPart, Size::ShortArticulatedPart);
		W.U16(P + 2, A.Entity);
		W.U8(P + 4, A.Part1);
		W.U8(P + 5, A.Part2);
		W.Bits(P + 6, 0, static_cast<uint8_t>(A.Dof1 & 7));
		W.Bits(P + 6, 3, static_cast<uint8_t>(A.Dof2 & 7));
		W.Bit(P + 6, 6, A.bEnabled1);
		W.Bit(P + 6, 7, A.bEnabled2);
		W.F32(P + 8, A.Value1);
		W.F32(P + 12, A.Value2);
	}

	inline void WriteRateControl(std::vector<uint8_t>& Out, const FRateControl& Rc, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::RateControl, Size::RateControl);
		W.U16(P + 2, Rc.Entity);
		W.U8(P + 4, Rc.Part);
		W.Bit(P + 5, 0, Rc.bPart);
		W.Bit(P + 5, 1, Rc.bLocal);
		W.F32(P + 8, Rc.XRate); W.F32(P + 12, Rc.YRate); W.F32(P + 16, Rc.ZRate);
		W.F32(P + 20, Rc.RollRate); W.F32(P + 24, Rc.PitchRate); W.F32(P + 28, Rc.YawRate);
	}

	inline void WriteCelestialSphere(std::vector<uint8_t>& Out, const FCelestialSphere& C, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::CelestialSphere, Size::CelestialSphere);
		W.U8(P + 2, C.Hour);
		W.U8(P + 3, C.Minute);
		W.Bit(P + 4, 0, C.bEphemeris); W.Bit(P + 4, 1, C.bSun); W.Bit(P + 4, 2, C.bMoon);
		W.Bit(P + 4, 3, C.bStars); W.Bit(P + 4, 4, C.bDateValid);
		W.U32(P + 8, C.Date);
		W.F32(P + 12, C.StarIntensity);
	}

	inline void WriteAtmosphere(std::vector<uint8_t>& Out, const FAtmosphere& A, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::Atmosphere, Size::Atmosphere);
		W.Bit(P + 2, 0, A.bModel);
		W.U8(P + 3, A.Humidity);
		W.F32(P + 4, A.AirTemperature);
		W.F32(P + 8, A.Visibility);
		W.F32(P + 12, A.WindSpeed);
		W.F32(P + 16, A.VerticalWind);
		W.F32(P + 20, A.WindDirection);
		W.F32(P + 24, A.Pressure);
	}

	inline void WriteWeatherControl(std::vector<uint8_t>& Out, const FWeatherControl& Wc, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::WeatherControl, Size::WeatherControl);
		W.U16(P + 2, Wc.EntityOrRegion);
		W.U8(P + 4, Wc.Layer);
		W.U8(P + 5, Wc.Humidity);
		W.Bit(P + 6, 0, Wc.bEnabled); W.Bit(P + 6, 1, Wc.bScud); W.Bit(P + 6, 2, Wc.bRandomWinds); W.Bit(P + 6, 3, Wc.bRandomLightning);
		W.Bits(P + 6, 4, static_cast<uint8_t>(Wc.CloudType & 15));
		W.Bits(P + 7, 0, static_cast<uint8_t>(Wc.Scope & 3));
		W.Bits(P + 7, 2, static_cast<uint8_t>(Wc.Severity & 7));
		const float Values[12] = { Wc.AirTemperature, Wc.Visibility, Wc.ScudFrequency, Wc.Coverage, Wc.Base, Wc.Thickness, Wc.Transition,
			Wc.WindSpeed, Wc.VerticalWind, Wc.WindDirection, Wc.Pressure, Wc.Aerosol };
		for (size_t I = 0; I < 12; ++I) { W.F32(P + 8 + 4 * I, Values[I]); }
	}

	inline void WriteViewControl(std::vector<uint8_t>& Out, const FViewControl& V, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::ViewControl, Size::ViewControl);
		W.U16(P + 2, V.View);
		W.U8(P + 4, V.Group);
		W.Bit(P + 5, 0, V.bX); W.Bit(P + 5, 1, V.bY); W.Bit(P + 5, 2, V.bZ);
		W.Bit(P + 5, 3, V.bRoll); W.Bit(P + 5, 4, V.bPitch); W.Bit(P + 5, 5, V.bYaw);
		W.U16(P + 6, V.Entity);
		W.F32(P + 8, V.X); W.F32(P + 12, V.Y); W.F32(P + 16, V.Z);
		W.F32(P + 20, V.Roll); W.F32(P + 24, V.Pitch); W.F32(P + 28, V.Yaw);
	}

	inline void WriteViewDefinition(std::vector<uint8_t>& Out, const FViewDefinition& V, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::ViewDefinition, Size::ViewDefinition);
		W.U16(P + 2, V.View);
		W.U8(P + 4, V.Group);
		W.Bit(P + 5, 0, V.bNear); W.Bit(P + 5, 1, V.bFar); W.Bit(P + 5, 2, V.bLeft);
		W.Bit(P + 5, 3, V.bRight); W.Bit(P + 5, 4, V.bTop); W.Bit(P + 5, 5, V.bBottom);
		W.Bits(P + 5, 6, static_cast<uint8_t>(V.Mirror & 3));
		W.Bits(P + 6, 3, static_cast<uint8_t>(V.Projection & 1));
		W.Bits(P + 6, 5, static_cast<uint8_t>(V.ViewType & 7));
		W.F32(P + 8, V.Near); W.F32(P + 12, V.Far); W.F32(P + 16, V.Left);
		W.F32(P + 20, V.Right); W.F32(P + 24, V.Top); W.F32(P + 28, V.Bottom);
	}

	inline void WriteCollisionSegment(std::vector<uint8_t>& Out, const FCollisionSegment& S, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::CollisionSegment, Size::CollisionSegment);
		W.U16(P + 2, S.Entity);
		W.U8(P + 4, S.Segment);
		W.Bit(P + 5, 0, S.bEnabled);
		W.F32(P + 8, S.X1); W.F32(P + 12, S.Y1); W.F32(P + 16, S.Z1);
		W.F32(P + 20, S.X2); W.F32(P + 24, S.Y2); W.F32(P + 28, S.Z2);
		W.U32(P + 32, S.Mask);
	}

	inline void WriteHatHotRequest(std::vector<uint8_t>& Out, const FHatHotRequest& H, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::HatHotRequest, Size::HatHotRequest);
		W.U16(P + 2, H.Id);
		W.Bits(P + 4, 0, static_cast<uint8_t>(H.Type & 3));
		W.Bit(P + 4, 2, H.bEntityCoordinates);
		W.U8(P + 5, H.UpdatePeriod);
		W.U16(P + 6, H.Entity);
		W.F64(P + 8, H.LatOrX);
		W.F64(P + 16, H.LonOrY);
		W.F64(P + 24, H.AltOrZ);
	}

	inline void WriteLosSegmentRequest(std::vector<uint8_t>& Out, const FLosSegmentRequest& L, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::LosSegmentRequest, Size::LosSegmentRequest);
		W.U16(P + 2, L.Id);
		W.Bit(P + 4, 0, L.bExtended);
		W.Bit(P + 4, 1, L.bSourceEntity);
		W.Bit(P + 4, 2, L.bDestinationEntity);
		W.Bit(P + 4, 3, L.bResponseEntity);
		W.Bit(P + 4, 4, L.bDestinationEntityValid);
		W.U8(P + 5, L.Alpha);
		W.U16(P + 6, L.SourceEntity);
		for (size_t I = 0; I < 3; ++I) { W.F64(P + 8 + 8 * I, L.Source[I]); W.F64(P + 32 + 8 * I, L.Destination[I]); }
		W.U32(P + 56, L.Mask);
		W.U8(P + 60, L.UpdatePeriod);
		W.U16(P + 62, L.DestinationEntity);
	}

	inline void WriteLosVectorRequest(std::vector<uint8_t>& Out, const FLosVectorRequest& L, bool bBigEndian = false)
	{
		FWriter W(Out, bBigEndian);
		const size_t P = W.Begin(Op::LosVectorRequest, Size::LosVectorRequest);
		W.U16(P + 2, L.Id);
		W.Bit(P + 4, 0, L.bExtended);
		W.Bit(P + 4, 1, L.bSourceEntity);
		W.Bit(P + 4, 2, L.bResponseEntity);
		W.U8(P + 5, L.Alpha);
		W.U16(P + 6, L.SourceEntity);
		W.F32(P + 8, L.Azimuth);
		W.F32(P + 12, L.Elevation);
		W.F32(P + 16, L.MinRange);
		W.F32(P + 20, L.MaxRange);
		for (size_t I = 0; I < 3; ++I) { W.F64(P + 24 + 8 * I, L.Source[I]); }
		W.U32(P + 48, L.Mask);
		W.U8(P + 52, L.UpdatePeriod);
	}
}
