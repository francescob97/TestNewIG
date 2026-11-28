// =============================================================================
//  DisPdu.h -- Le PDU di DIS (IEEE 1278.1) che servono a un IG. STRATO: C++ PURO.
//
//  DIS (Distributed Interactive Simulation) non ha un capo: ogni simulatore
//  manda in broadcast (o multicast) lo stato delle SUE entita', a intervalli
//  e quando cambiano piu' di una soglia, e tutti ascoltano tutti. Un IG ascolta
//  e disegna; se vuole, pubblica le sue (la camera, un velivolo pilotato).
//
//  Una PDU (Protocol Data Unit) e' un datagramma UDP: un'intestazione di 12
//  byte (versione, esercitazione, tipo, famiglia, timestamp, lunghezza) e il
//  corpo. Tutto BIG-ENDIAN (l'ordine di rete), sempre.
//
//  Qui: Entity State (1), Fire (2), Detonation (3), Entity State Update (67,
//  solo DIS 7). Le altre si riconoscono e si contano.
//
//  Le misure sono quelle dello standard (1278.1-2012, compatibili con il
//  1998 per queste PDU); i test le confrontano con open-dis (un'altra
//  implementazione, in Python, da PyPI) e con la scrittura in Python della
//  pipeline (geoworld/dis.py).
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Entities/Bytes.h"
#include "Entities/DeadReckoning.h"
#include "Entities/EntityState.h"

namespace GeoWorld::Dis
{
	using Entities::FByteReader;
	using Entities::FByteWriter;
	using Entities::FEntityKind;

	namespace PduType
	{
		constexpr uint8_t EntityState = 1, Fire = 2, Detonation = 3, EntityStateUpdate = 67;
	}

	namespace Family
	{
		constexpr uint8_t EntityInformation = 1, Warfare = 2;
	}

	constexpr size_t HeaderBytes = 12;
	constexpr size_t EntityStateBytes = 144;
	constexpr size_t EntityStateUpdateBytes = 72;
	constexpr size_t FireBytes = 96;
	constexpr size_t DetonationBytes = 104;
	constexpr size_t VariableParameterBytes = 16;

	/** I bit dell'aspetto (le piattaforme: terra, aria, mare). */
	namespace Appearance
	{
		constexpr uint32_t DamageShift = 3, DamageMask = 3u << 3;
		constexpr uint32_t SmokeShift = 5, SmokeMask = 3u << 5;
		/** Terra: fari, luci posteriori, stop. Aria: atterraggio, navigazione, anticollisione. Mare: -, luci di via, -. */
		constexpr uint32_t Light12 = 1u << 12, Light13 = 1u << 13, Light14 = 1u << 14;
		constexpr uint32_t Flaming = 1u << 15;
		constexpr uint32_t Frozen = 1u << 20;
		constexpr uint32_t PowerPlantOn = 1u << 21;
		constexpr uint32_t Deactivated = 1u << 22;
	}

	struct FEntityId
	{
		uint16_t Site = 0, Application = 0, Entity = 0;

		/** Il numero nativo della chiave del registro: sito, applicazione, entita' (48 bit). */
		uint64_t Packed() const { return (static_cast<uint64_t>(Site) << 32) | (static_cast<uint64_t>(Application) << 16) | Entity; }
		static FEntityId FromPacked(uint64_t Value)
		{
			FEntityId Id;
			Id.Site = static_cast<uint16_t>((Value >> 32) & 0xFFFF);
			Id.Application = static_cast<uint16_t>((Value >> 16) & 0xFFFF);
			Id.Entity = static_cast<uint16_t>(Value & 0xFFFF);
			return Id;
		}
		bool operator==(const FEntityId& O) const { return Site == O.Site && Application == O.Application && Entity == O.Entity; }
		std::string Text() const { return std::to_string(Site) + ":" + std::to_string(Application) + ":" + std::to_string(Entity); }
	};

	struct FHeader
	{
		/** 5 (1995), 6 (1998), 7 (2012). */
		uint8_t Version = 7;
		uint8_t Exercise = 1;
		uint8_t Type = 0;
		uint8_t Family = 0;
		/** 31 bit di "dentro l'ora" (unita' di 3600/2^31 s) + il bit 0: 1 assoluto (UTC), 0 relativo. */
		uint32_t Timestamp = 0;
		uint16_t Length = 0;
		/** DIS 7: lo stato della PDU (byte 10); prima era imbottitura. */
		uint8_t Status = 0;
	};

	/**
	 * Un parametro variabile (16 byte). Tipo 0, una PARTE ARTICOLATA: a che
	 * parte e' attaccata, il tipo del parametro (classe multiplo di 32 +
	 * metrica) e il valore (radianti, metri, o le loro velocita'). Tipo 1, una
	 * PARTE AGGANCIATA: la stazione e il tipo del carico.
	 */
	struct FVariableParameter
	{
		uint8_t RecordType = 0;
		/** Articolata: il contatore dei cambiamenti. Agganciata: 1 se staccata. */
		uint8_t ChangeOrDetached = 0;
		uint16_t AttachedTo = 0;
		/** Articolata: classe + metrica. Agganciata: la stazione. */
		uint32_t ParameterType = 0;
		float Value = 0.0f;
		FEntityKind StoreKind;
	};

	struct FDeadReckoning
	{
		/** 1 fermo, 2 FPW, 3 RPW, 4 RVW, 5 FVW, 6 FPB, 7 RPB, 8 RVB, 9 FVB (EDeadReckoning ha gli stessi numeri). */
		uint8_t Algorithm = 0;
		uint8_t Other[15] = {};
		/** Negli assi del mondo (ECEF) per gli algoritmi W, del corpo per i B: m/s². */
		float Acceleration[3] = { 0, 0, 0 };
		/** Negli assi del corpo, rad/s. */
		float AngularVelocity[3] = { 0, 0, 0 };
	};

	struct FEntityStatePdu
	{
		FHeader Header;
		FEntityId Id;
		uint8_t Force = 0;
		FEntityKind Kind;
		FEntityKind AlternativeKind;
		/** ECEF, m/s. */
		float Velocity[3] = { 0, 0, 0 };
		/** ECEF, m. */
		double Location[3] = { 0, 0, 0 };
		/** psi, theta, phi: radianti, rispetto agli assi ECEF (la trappola 2). */
		float Orientation[3] = { 0, 0, 0 };
		uint32_t Appearance = 0;
		FDeadReckoning DeadReckoning;
		uint8_t MarkingCharacterSet = 1;
		/** 11 caratteri al massimo (ASCII). */
		std::string Marking;
		uint32_t Capabilities = 0;
		std::vector<FVariableParameter> Parameters;
	};

	/** DIS 7: lo stato senza il tipo, il nome, l'estrapolazione (per chi c'e' gia'). */
	struct FEntityStateUpdatePdu
	{
		FHeader Header;
		FEntityId Id;
		float Velocity[3] = { 0, 0, 0 };
		double Location[3] = { 0, 0, 0 };
		float Orientation[3] = { 0, 0, 0 };
		uint32_t Appearance = 0;
		std::vector<FVariableParameter> Parameters;
	};

	struct FMunitionDescriptor
	{
		FEntityKind Munition;
		uint16_t Warhead = 0, Fuse = 0, Quantity = 0, Rate = 0;
	};

	struct FFirePdu
	{
		FHeader Header;
		FEntityId Shooter, Target, Munition;
		/** L'evento: sito, applicazione, numero (lega lo sparo alla sua detonazione). */
		FEntityId Event;
		uint32_t FireMissionIndex = 0;
		double Location[3] = { 0, 0, 0 };
		FMunitionDescriptor Descriptor;
		float Velocity[3] = { 0, 0, 0 };
		float Range = 0.0f;
	};

	struct FDetonationPdu
	{
		FHeader Header;
		FEntityId Shooter, Target, Munition, Event;
		float Velocity[3] = { 0, 0, 0 };
		double Location[3] = { 0, 0, 0 };
		FMunitionDescriptor Descriptor;
		/** Negli assi dell'entita' colpita, m. */
		float LocationInEntity[3] = { 0, 0, 0 };
		/** 1 impatto sull'entita', 3 impatto al suolo, 5 detonazione, ... (l'enumerazione di DIS). */
		uint8_t Result = 0;
		std::vector<FVariableParameter> Parameters;
	};

	/** Una PDU letta: Type dice quale dei campi vale. */
	struct FPdu
	{
		FHeader Header;
		FEntityStatePdu EntityState;
		FEntityStateUpdatePdu EntityStateUpdate;
		FFirePdu Fire;
		FDetonationPdu Detonation;
	};

	// =========================================================================
	//  Leggere
	// =========================================================================

	namespace Detail
	{
		inline FEntityId ReadId(const FByteReader& R, size_t At)
		{
			FEntityId Id;
			Id.Site = R.U16(At);
			Id.Application = R.U16(At + 2);
			Id.Entity = R.U16(At + 4);
			return Id;
		}

		inline FEntityKind ReadKind(const FByteReader& R, size_t At)
		{
			FEntityKind K;
			K.Kind = R.U8(At);
			K.Domain = R.U8(At + 1);
			K.Country = R.U16(At + 2);
			K.Category = R.U8(At + 4);
			K.Subcategory = R.U8(At + 5);
			K.Specific = R.U8(At + 6);
			K.Extra = R.U8(At + 7);
			return K;
		}

		inline FMunitionDescriptor ReadDescriptor(const FByteReader& R, size_t At)
		{
			FMunitionDescriptor D;
			D.Munition = ReadKind(R, At);
			D.Warhead = R.U16(At + 8);
			D.Fuse = R.U16(At + 10);
			D.Quantity = R.U16(At + 12);
			D.Rate = R.U16(At + 14);
			return D;
		}

		inline FVariableParameter ReadParameter(const FByteReader& R, size_t At)
		{
			FVariableParameter P;
			P.RecordType = R.U8(At);
			P.ChangeOrDetached = R.U8(At + 1);
			P.AttachedTo = R.U16(At + 2);
			P.ParameterType = R.U32(At + 4);
			if (P.RecordType == 1) { P.StoreKind = ReadKind(R, At + 8); }
			else { P.Value = R.F32(At + 8); }
			return P;
		}

		inline bool ReadParameters(const FByteReader& R, size_t At, size_t Count, size_t Length, std::vector<FVariableParameter>& Out, std::string& Error)
		{
			if (At + Count * VariableParameterBytes > Length)
			{
				Error = std::to_string(Count) + " parametri variabili non stanno nella PDU";
				return false;
			}
			Out.clear();
			for (size_t I = 0; I < Count; ++I) { Out.push_back(ReadParameter(R, At + I * VariableParameterBytes)); }
			return true;
		}
	}

	/**
	 * Legge una PDU. False se e' rotta (corta, la lunghezza dell'intestazione
	 * che non torna, i parametri che escono). Una PDU di un tipo che non
	 * leggiamo e' valida: Header.Type dice quale era.
	 */
	inline bool ParsePdu(const uint8_t* Data, size_t Size, FPdu& Out, std::string& Error)
	{
		using namespace Detail;
		if (Size < HeaderBytes) { Error = "PDU piu' corta dell'intestazione"; return false; }
		const FByteReader R(Data, true);
		FHeader H;
		H.Version = R.U8(0);
		H.Exercise = R.U8(1);
		H.Type = R.U8(2);
		H.Family = R.U8(3);
		H.Timestamp = R.U32(4);
		H.Length = R.U16(8);
		H.Status = R.U8(10);
		Out.Header = H;
		if (H.Version < 4 || H.Version > 7) { Error = "versione " + std::to_string(H.Version) + " (servono le 4-7)"; return false; }
		if (H.Length < HeaderBytes || H.Length > Size) { Error = "la lunghezza dell'intestazione (" + std::to_string(H.Length) + ") non torna con il datagramma (" + std::to_string(Size) + ")"; return false; }
		const size_t Length = H.Length;
		switch (H.Type)
		{
		case PduType::EntityState:
		{
			if (Length < EntityStateBytes) { Error = "Entity State corta"; return false; }
			FEntityStatePdu& E = Out.EntityState;
			E.Header = H;
			E.Id = ReadId(R, 12);
			E.Force = R.U8(18);
			const size_t Count = R.U8(19);
			E.Kind = ReadKind(R, 20);
			E.AlternativeKind = ReadKind(R, 28);
			for (size_t I = 0; I < 3; ++I)
			{
				E.Velocity[I] = R.F32(36 + 4 * I);
				E.Location[I] = R.F64(48 + 8 * I);
				E.Orientation[I] = R.F32(72 + 4 * I);
			}
			E.Appearance = R.U32(84);
			E.DeadReckoning.Algorithm = R.U8(88);
			for (size_t I = 0; I < 15; ++I) { E.DeadReckoning.Other[I] = R.U8(89 + I); }
			for (size_t I = 0; I < 3; ++I)
			{
				E.DeadReckoning.Acceleration[I] = R.F32(104 + 4 * I);
				E.DeadReckoning.AngularVelocity[I] = R.F32(116 + 4 * I);
			}
			E.MarkingCharacterSet = R.U8(128);
			E.Marking.clear();
			for (size_t I = 0; I < 11; ++I)
			{
				const uint8_t C = R.U8(129 + I);
				if (C == 0) { break; }
				E.Marking.push_back(static_cast<char>(C));
			}
			while (!E.Marking.empty() && E.Marking.back() == ' ') { E.Marking.pop_back(); }
			E.Capabilities = R.U32(140);
			return ReadParameters(R, EntityStateBytes, Count, Length, E.Parameters, Error);
		}
		case PduType::EntityStateUpdate:
		{
			if (Length < EntityStateUpdateBytes) { Error = "Entity State Update corta"; return false; }
			FEntityStateUpdatePdu& U = Out.EntityStateUpdate;
			U.Header = H;
			U.Id = ReadId(R, 12);
			const size_t Count = R.U8(19);
			for (size_t I = 0; I < 3; ++I)
			{
				U.Velocity[I] = R.F32(20 + 4 * I);
				U.Location[I] = R.F64(32 + 8 * I);
				U.Orientation[I] = R.F32(56 + 4 * I);
			}
			U.Appearance = R.U32(68);
			return ReadParameters(R, EntityStateUpdateBytes, Count, Length, U.Parameters, Error);
		}
		case PduType::Fire:
		{
			if (Length < FireBytes) { Error = "Fire corta"; return false; }
			FFirePdu& F = Out.Fire;
			F.Header = H;
			F.Shooter = ReadId(R, 12);
			F.Target = ReadId(R, 18);
			F.Munition = ReadId(R, 24);
			F.Event = ReadId(R, 30);
			F.FireMissionIndex = R.U32(36);
			for (size_t I = 0; I < 3; ++I) { F.Location[I] = R.F64(40 + 8 * I); F.Velocity[I] = R.F32(80 + 4 * I); }
			F.Descriptor = ReadDescriptor(R, 64);
			F.Range = R.F32(92);
			return true;
		}
		case PduType::Detonation:
		{
			if (Length < DetonationBytes) { Error = "Detonation corta"; return false; }
			FDetonationPdu& D = Out.Detonation;
			D.Header = H;
			D.Shooter = ReadId(R, 12);
			D.Target = ReadId(R, 18);
			D.Munition = ReadId(R, 24);
			D.Event = ReadId(R, 30);
			for (size_t I = 0; I < 3; ++I)
			{
				D.Velocity[I] = R.F32(36 + 4 * I);
				D.Location[I] = R.F64(48 + 8 * I);
				D.LocationInEntity[I] = R.F32(88 + 4 * I);
			}
			D.Descriptor = ReadDescriptor(R, 72);
			D.Result = R.U8(100);
			return ReadParameters(R, DetonationBytes, R.U8(101), Length, D.Parameters, Error);
		}
		default:
			return true;
		}
	}

	// =========================================================================
	//  Scrivere
	// =========================================================================

	namespace Detail
	{
		inline void WriteHeader(FByteWriter& W, size_t P, const FHeader& H, uint8_t Type, uint8_t InFamily, size_t Length)
		{
			W.U8(P, H.Version);
			W.U8(P + 1, H.Exercise);
			W.U8(P + 2, Type);
			W.U8(P + 3, InFamily);
			W.U32(P + 4, H.Timestamp);
			W.U16(P + 8, static_cast<uint16_t>(Length));
			W.U8(P + 10, H.Version >= 7 ? H.Status : 0);
		}

		inline void WriteId(FByteWriter& W, size_t At, const FEntityId& Id)
		{
			W.U16(At, Id.Site);
			W.U16(At + 2, Id.Application);
			W.U16(At + 4, Id.Entity);
		}

		inline void WriteKind(FByteWriter& W, size_t At, const FEntityKind& K)
		{
			W.U8(At, K.Kind);
			W.U8(At + 1, K.Domain);
			W.U16(At + 2, K.Country);
			W.U8(At + 4, K.Category);
			W.U8(At + 5, K.Subcategory);
			W.U8(At + 6, K.Specific);
			W.U8(At + 7, K.Extra);
		}

		inline void WriteDescriptor(FByteWriter& W, size_t At, const FMunitionDescriptor& D)
		{
			WriteKind(W, At, D.Munition);
			W.U16(At + 8, D.Warhead);
			W.U16(At + 10, D.Fuse);
			W.U16(At + 12, D.Quantity);
			W.U16(At + 14, D.Rate);
		}

		inline void WriteParameters(FByteWriter& W, size_t At, const std::vector<FVariableParameter>& Parameters)
		{
			for (size_t I = 0; I < Parameters.size(); ++I)
			{
				const FVariableParameter& V = Parameters[I];
				const size_t P = At + I * VariableParameterBytes;
				W.U8(P, V.RecordType);
				W.U8(P + 1, V.ChangeOrDetached);
				W.U16(P + 2, V.AttachedTo);
				W.U32(P + 4, V.ParameterType);
				if (V.RecordType == 1) { WriteKind(W, P + 8, V.StoreKind); }
				else { W.F32(P + 8, V.Value); }
			}
		}

		/** Apre una PDU lunga Length (tutta a zero) in fondo a Out; ritorna dove comincia. */
		inline size_t Open(std::vector<uint8_t>& Out, size_t Length)
		{
			const size_t Start = Out.size();
			Out.resize(Start + Length, 0);
			return Start;
		}
	}

	inline void WriteEntityState(std::vector<uint8_t>& Out, const FEntityStatePdu& E)
	{
		using namespace Detail;
		const size_t Count = std::min<size_t>(E.Parameters.size(), 255);
		const size_t Length = EntityStateBytes + Count * VariableParameterBytes;
		const size_t P = Open(Out, Length);
		FByteWriter W(Out, true);
		WriteHeader(W, P, E.Header, PduType::EntityState, Family::EntityInformation, Length);
		WriteId(W, P + 12, E.Id);
		W.U8(P + 18, E.Force);
		W.U8(P + 19, static_cast<uint8_t>(Count));
		WriteKind(W, P + 20, E.Kind);
		WriteKind(W, P + 28, E.AlternativeKind);
		for (size_t I = 0; I < 3; ++I)
		{
			W.F32(P + 36 + 4 * I, E.Velocity[I]);
			W.F64(P + 48 + 8 * I, E.Location[I]);
			W.F32(P + 72 + 4 * I, E.Orientation[I]);
		}
		W.U32(P + 84, E.Appearance);
		W.U8(P + 88, E.DeadReckoning.Algorithm);
		for (size_t I = 0; I < 15; ++I) { W.U8(P + 89 + I, E.DeadReckoning.Other[I]); }
		for (size_t I = 0; I < 3; ++I)
		{
			W.F32(P + 104 + 4 * I, E.DeadReckoning.Acceleration[I]);
			W.F32(P + 116 + 4 * I, E.DeadReckoning.AngularVelocity[I]);
		}
		W.U8(P + 128, E.MarkingCharacterSet);
		for (size_t I = 0; I < 11 && I < E.Marking.size(); ++I) { W.U8(P + 129 + I, static_cast<uint8_t>(E.Marking[I])); }
		W.U32(P + 140, E.Capabilities);
		std::vector<FVariableParameter> Kept(E.Parameters.begin(), E.Parameters.begin() + static_cast<std::ptrdiff_t>(Count));
		WriteParameters(W, P + EntityStateBytes, Kept);
	}

	inline void WriteEntityStateUpdate(std::vector<uint8_t>& Out, const FEntityStateUpdatePdu& U)
	{
		using namespace Detail;
		const size_t Count = std::min<size_t>(U.Parameters.size(), 255);
		const size_t Length = EntityStateUpdateBytes + Count * VariableParameterBytes;
		const size_t P = Open(Out, Length);
		FByteWriter W(Out, true);
		WriteHeader(W, P, U.Header, PduType::EntityStateUpdate, Family::EntityInformation, Length);
		WriteId(W, P + 12, U.Id);
		W.U8(P + 19, static_cast<uint8_t>(Count));
		for (size_t I = 0; I < 3; ++I)
		{
			W.F32(P + 20 + 4 * I, U.Velocity[I]);
			W.F64(P + 32 + 8 * I, U.Location[I]);
			W.F32(P + 56 + 4 * I, U.Orientation[I]);
		}
		W.U32(P + 68, U.Appearance);
		std::vector<FVariableParameter> Kept(U.Parameters.begin(), U.Parameters.begin() + static_cast<std::ptrdiff_t>(Count));
		WriteParameters(W, P + EntityStateUpdateBytes, Kept);
	}

	inline void WriteFire(std::vector<uint8_t>& Out, const FFirePdu& F)
	{
		using namespace Detail;
		const size_t P = Open(Out, FireBytes);
		FByteWriter W(Out, true);
		WriteHeader(W, P, F.Header, PduType::Fire, Family::Warfare, FireBytes);
		WriteId(W, P + 12, F.Shooter);
		WriteId(W, P + 18, F.Target);
		WriteId(W, P + 24, F.Munition);
		WriteId(W, P + 30, F.Event);
		W.U32(P + 36, F.FireMissionIndex);
		for (size_t I = 0; I < 3; ++I) { W.F64(P + 40 + 8 * I, F.Location[I]); W.F32(P + 80 + 4 * I, F.Velocity[I]); }
		WriteDescriptor(W, P + 64, F.Descriptor);
		W.F32(P + 92, F.Range);
	}

	inline void WriteDetonation(std::vector<uint8_t>& Out, const FDetonationPdu& D)
	{
		using namespace Detail;
		const size_t Count = std::min<size_t>(D.Parameters.size(), 255);
		const size_t Length = DetonationBytes + Count * VariableParameterBytes;
		const size_t P = Open(Out, Length);
		FByteWriter W(Out, true);
		WriteHeader(W, P, D.Header, PduType::Detonation, Family::Warfare, Length);
		WriteId(W, P + 12, D.Shooter);
		WriteId(W, P + 18, D.Target);
		WriteId(W, P + 24, D.Munition);
		WriteId(W, P + 30, D.Event);
		for (size_t I = 0; I < 3; ++I)
		{
			W.F32(P + 36 + 4 * I, D.Velocity[I]);
			W.F64(P + 48 + 8 * I, D.Location[I]);
			W.F32(P + 88 + 4 * I, D.LocationInEntity[I]);
		}
		WriteDescriptor(W, P + 72, D.Descriptor);
		W.U8(P + 100, D.Result);
		W.U8(P + 101, static_cast<uint8_t>(Count));
		std::vector<FVariableParameter> Kept(D.Parameters.begin(), D.Parameters.begin() + static_cast<std::ptrdiff_t>(Count));
		WriteParameters(W, P + DetonationBytes, Kept);
	}

	// =========================================================================
	//  I testi (comandi, impostazioni)
	// =========================================================================

	/** "1.2.105.1.0.0.0" (sette numeri; quelli che mancano a destra sono zero). False se non e' un tipo. */
	inline bool ParseKindText(const std::string& Text, FEntityKind& Out)
	{
		std::vector<uint32_t> Fields;
		size_t At = 0;
		while (true)
		{
			const size_t Dot = Text.find('.', At);
			const std::string Part = Text.substr(At, Dot == std::string::npos ? std::string::npos : Dot - At);
			if (Part.empty() || Part.size() > 5 || Part.find_first_not_of("0123456789") != std::string::npos) { return false; }
			Fields.push_back(static_cast<uint32_t>(std::stoul(Part)));
			if (Dot == std::string::npos) { break; }
			At = Dot + 1;
		}
		if (Fields.size() > 7) { return false; }
		Fields.resize(7, 0);
		for (size_t I = 0; I < 7; ++I) { if (Fields[I] > (I == 2 ? 65535u : 255u)) { return false; } }
		Out.Kind = static_cast<uint8_t>(Fields[0]); Out.Domain = static_cast<uint8_t>(Fields[1]); Out.Country = static_cast<uint16_t>(Fields[2]);
		Out.Category = static_cast<uint8_t>(Fields[3]); Out.Subcategory = static_cast<uint8_t>(Fields[4]); Out.Specific = static_cast<uint8_t>(Fields[5]);
		Out.Extra = static_cast<uint8_t>(Fields[6]);
		return true;
	}

	/** "1:3001:7" -> l'id. False se non sono tre numeri da 0 a 65535. */
	inline bool ParseIdText(const std::string& Text, FEntityId& Out)
	{
		uint32_t Parts[3] = { 0, 0, 0 };
		size_t At = 0;
		for (int I = 0; I < 3; ++I)
		{
			const size_t Colon = Text.find(':', At);
			if ((I < 2) != (Colon != std::string::npos)) { return false; }
			const std::string Part = Text.substr(At, Colon == std::string::npos ? std::string::npos : Colon - At);
			if (Part.empty() || Part.size() > 5 || Part.find_first_not_of("0123456789") != std::string::npos) { return false; }
			Parts[I] = static_cast<uint32_t>(std::stoul(Part));
			if (Parts[I] > 65535u) { return false; }
			At = Colon + 1;
		}
		Out.Site = static_cast<uint16_t>(Parts[0]);
		Out.Application = static_cast<uint16_t>(Parts[1]);
		Out.Entity = static_cast<uint16_t>(Parts[2]);
		return true;
	}

	// =========================================================================
	//  Il timestamp
	// =========================================================================

	/** Dai secondi dentro l'ora al timestamp di DIS (31 bit + il bit "assoluto"). */
	inline uint32_t MakeTimestamp(double SecondsInHour, bool bAbsolute)
	{
		double S = SecondsInHour - 3600.0 * static_cast<double>(static_cast<int64_t>(SecondsInHour / 3600.0));
		if (S < 0.0) { S += 3600.0; }
		uint64_t Units = static_cast<uint64_t>(S / Entities::DisTimeUnitSeconds);
		if (Units > 0x7FFFFFFFull) { Units = 0x7FFFFFFFull; }
		return static_cast<uint32_t>(Units << 1) | (bAbsolute ? 1u : 0u);
	}
}
