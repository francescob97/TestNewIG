// =============================================================================
//  RprFom.h -- L'RPR-FOM 2.0: le entita' e gli spari di HLA. STRATO: C++ PURO.
//
//  HLA (IEEE 1516) e' un'architettura, non un formato: i federati parlano
//  attraverso un RTI (un programma di terze parti), e il FOM dice quali
//  oggetti e interazioni esistono. Il FOM delle simulazioni militari e'
//  l'RPR-FOM (Real-time Platform Reference, SISO-STD-001): e' DIS rifatto in
//  HLA. Gli stessi numeri (i tipi delle entita', gli algoritmi di
//  estrapolazione, le classi delle parti), in strutture diverse:
//
//   - un'entita' e' un OGGETTO (BaseEntity.PhysicalEntity, o una sua
//     sottoclasse: Platform, Aircraft, GroundVehicle...), con un nome;
//   - i suoi ATTRIBUTI arrivano a pezzi: solo quelli cambiati (Spatial a ogni
//     soglia, il resto quando cambia). Il traduttore li accumula;
//   - Spatial e' un record variante: l'algoritmo di estrapolazione decide
//     quali campi ci sono (posizione, assetto, velocita', accelerazione,
//     velocita' angolari);
//   - lo sparo e la detonazione sono INTERAZIONI (WeaponFire,
//     MunitionDetonation), che nominano le entita' con il nome dell'oggetto.
//
//  Il traduttore produce le stesse cose della sorgente DIS (FEntityUpdate,
//  gli eventi di sparo e detonazione): l'RTI, il thread e le maniglie degli
//  attributi stanno nel modulo opzionale GeoHla, che gli passa i valori per
//  NOME. Qui niente RTI: si prova senza.
// =============================================================================
#pragma once

#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "Dis/DisTranslator.h"
#include "Entities/DeadReckoning.h"
#include "Entities/EntityFrames.h"
#include "Entities/EntityRegistry.h"
#include "Hla/HlaEncoding.h"

namespace GeoWorld::Hla
{
	using Core::FEcef;
	using Entities::FEntityKind;
	using Entities::FEntityKey;
	using Entities::FEntityUpdate;

	/** I nomi del FOM (RPR-FOM 2.0, IEEE 1516-2010). */
	namespace Rpr
	{
		constexpr const char* PhysicalEntity = "HLAobjectRoot.BaseEntity.PhysicalEntity";
		constexpr const char* Platform = "HLAobjectRoot.BaseEntity.PhysicalEntity.Platform";
		constexpr const char* WeaponFire = "HLAinteractionRoot.WeaponFire";
		constexpr const char* MunitionDetonation = "HLAinteractionRoot.MunitionDetonation";

		constexpr const char* EntityType = "EntityType";
		constexpr const char* EntityIdentifier = "EntityIdentifier";
		constexpr const char* Spatial = "Spatial";
		constexpr const char* Marking = "Marking";
		constexpr const char* ForceIdentifier = "ForceIdentifier";
		constexpr const char* DamageState = "DamageState";
		constexpr const char* ArticulatedParametersArray = "ArticulatedParametersArray";
		constexpr const char* EngineSmokeOn = "EngineSmokeOn";
		constexpr const char* SmokePlumePresent = "SmokePlumePresent";
		constexpr const char* FlamesPresent = "FlamesPresent";
		constexpr const char* PowerPlantOn = "PowerPlantOn";
		// Platform:
		constexpr const char* LandingLightsOn = "LandingLightsOn";
		constexpr const char* NavigationLightsOn = "NavigationLightsOn";
		constexpr const char* AntiCollisionLightsOn = "AntiCollisionLightsOn";
		constexpr const char* HeadLightsOn = "HeadLightsOn";
		constexpr const char* TailLightsOn = "TailLightsOn";
		constexpr const char* BrakeLightsOn = "BrakeLightsOn";
		constexpr const char* RunningLightsOn = "RunningLightsOn";

		// I parametri delle interazioni.
		constexpr const char* FiringObjectIdentifier = "FiringObjectIdentifier";
		constexpr const char* TargetObjectIdentifier = "TargetObjectIdentifier";
		constexpr const char* FiringLocation = "FiringLocation";
		constexpr const char* InitialVelocityVector = "InitialVelocityVector";
		constexpr const char* MunitionType = "MunitionType";
		constexpr const char* FireControlSolutionRange = "FireControlSolutionRange";
		constexpr const char* DetonationLocation = "DetonationLocation";
		constexpr const char* DetonationResultCode = "DetonationResultCode";
		constexpr const char* FinalVelocityVector = "FinalVelocityVector";

		/** Gli attributi che chiediamo all'RTI: quelli di PhysicalEntity e, per le piattaforme, le luci. */
		inline std::vector<std::string> PhysicalEntityAttributes()
		{
			return { EntityType, EntityIdentifier, Spatial, Marking, ForceIdentifier, DamageState, ArticulatedParametersArray,
				EngineSmokeOn, SmokePlumePresent, FlamesPresent, PowerPlantOn };
		}
		inline std::vector<std::string> PlatformAttributes()
		{
			std::vector<std::string> All = PhysicalEntityAttributes();
			for (const char* Name : { LandingLightsOn, NavigationLightsOn, AntiCollisionLightsOn, HeadLightsOn, TailLightsOn, BrakeLightsOn, RunningLightsOn })
			{
				All.push_back(Name);
			}
			return All;
		}
	}

	/** I valori degli attributi (o dei parametri) per nome, come li consegna il modulo dell'RTI. */
	using FValues = std::map<std::string, std::vector<uint8_t>>;

	// =========================================================================
	//  Le strutture
	// =========================================================================

	/** Spatial: il record variante dell'RPR-FOM. Quali campi valgono lo dice l'algoritmo. */
	struct FSpatial
	{
		/** 0 altro, 1 fermo, 2 FPW ... 9 FVB: gli stessi numeri di DIS. */
		uint8_t Algorithm = 1;
		double Location[3] = { 0, 0, 0 };
		bool bFrozen = false;
		/** psi, theta, phi: radianti rispetto agli assi ECEF, come DIS. */
		float Orientation[3] = { 0, 0, 0 };
		float Velocity[3] = { 0, 0, 0 };
		/** Nel mondo per gli algoritmi W, nel corpo per i B (come DIS). */
		float Acceleration[3] = { 0, 0, 0 };
		float AngularVelocity[3] = { 0, 0, 0 };
	};

	/** Che campi ha l'alternativa di un algoritmo: velocita', accelerazione, velocita' angolari. */
	inline void SpatialFields(uint8_t Algorithm, bool& bVelocity, bool& bAcceleration, bool& bAngular)
	{
		switch (Algorithm)
		{
		case 2: case 6: bVelocity = true; bAcceleration = false; bAngular = false; return;   // FP: SpatialFPStruct
		case 3: case 7: bVelocity = true; bAcceleration = false; bAngular = true; return;    // RP: SpatialRPStruct
		case 4: case 8: bVelocity = true; bAcceleration = true; bAngular = true; return;     // RV: SpatialRVStruct
		case 5: case 9: bVelocity = true; bAcceleration = true; bAngular = false; return;    // FV: SpatialFVStruct
		default: bVelocity = false; bAcceleration = false; bAngular = false; return;          // altro, fermo: SpatialStaticStruct
		}
	}

	/**
	 * Spatial: il discriminante (un ottetto), l'imbottitura fino a 8 (c'e' un
	 * double), poi WorldLocation (3 double), IsFrozen (un ottetto), imbottitura
	 * fino a 4, Orientation (3 float) e, secondo l'algoritmo, VelocityVector,
	 * AccelerationVector, AngularVelocity (3 float ciascuno).
	 */
	inline bool DecodeSpatial(const std::vector<uint8_t>& Bytes, FSpatial& Out)
	{
		FDecoder D(Bytes.data(), Bytes.size());
		FSpatial S;
		S.Algorithm = D.Octet();
		D.Align(8);
		for (double& V : S.Location) { V = D.F64(); }
		S.bFrozen = D.Octet() != 0;
		for (float& V : S.Orientation) { V = D.F32(); }
		bool bVelocity = false, bAcceleration = false, bAngular = false;
		SpatialFields(S.Algorithm, bVelocity, bAcceleration, bAngular);
		if (bVelocity) { for (float& V : S.Velocity) { V = D.F32(); } }
		if (bAcceleration) { for (float& V : S.Acceleration) { V = D.F32(); } }
		if (bAngular) { for (float& V : S.AngularVelocity) { V = D.F32(); } }
		if (!D.Ok()) { return false; }
		Out = S;
		return true;
	}

	inline std::vector<uint8_t> EncodeSpatial(const FSpatial& S)
	{
		std::vector<uint8_t> Bytes;
		FEncoder E(Bytes);
		E.Octet(S.Algorithm);
		E.Align(8);
		for (double V : S.Location) { E.F64(V); }
		E.Octet(S.bFrozen ? 1 : 0);
		for (float V : S.Orientation) { E.F32(V); }
		bool bVelocity = false, bAcceleration = false, bAngular = false;
		SpatialFields(S.Algorithm, bVelocity, bAcceleration, bAngular);
		if (bVelocity) { for (float V : S.Velocity) { E.F32(V); } }
		if (bAcceleration) { for (float V : S.Acceleration) { E.F32(V); } }
		if (bAngular) { for (float V : S.AngularVelocity) { E.F32(V); } }
		return Bytes;
	}

	/** EntityTypeStruct: come in DIS (otto byte, il paese su due). */
	inline bool DecodeEntityType(FDecoder& D, FEntityKind& Out)
	{
		FEntityKind K;
		K.Kind = D.Octet();
		K.Domain = D.Octet();
		K.Country = D.U16();
		K.Category = D.Octet();
		K.Subcategory = D.Octet();
		K.Specific = D.Octet();
		K.Extra = D.Octet();
		if (!D.Ok()) { return false; }
		Out = K;
		return true;
	}

	inline void EncodeEntityType(FEncoder& E, const FEntityKind& K)
	{
		E.Octet(K.Kind);
		E.Octet(K.Domain);
		E.U16(K.Country);
		E.Octet(K.Category);
		E.Octet(K.Subcategory);
		E.Octet(K.Specific);
		E.Octet(K.Extra);
	}

	/** EntityIdentifierStruct: sito, applicazione, entita' (tre HLAunsignedInteger16BE). */
	inline bool DecodeEntityIdentifier(const std::vector<uint8_t>& Bytes, Dis::FEntityId& Out)
	{
		FDecoder D(Bytes.data(), Bytes.size());
		Dis::FEntityId Id;
		Id.Site = D.U16();
		Id.Application = D.U16();
		Id.Entity = D.U16();
		if (!D.Ok()) { return false; }
		Out = Id;
		return true;
	}

	/** MarkingStruct: la codifica (1 ASCII) e 11 ottetti. */
	inline bool DecodeMarking(const std::vector<uint8_t>& Bytes, std::string& Out)
	{
		if (Bytes.size() < 12) { return false; }
		std::string Text;
		for (size_t I = 1; I < 12 && Bytes[I] != 0; ++I) { Text.push_back(static_cast<char>(Bytes[I])); }
		while (!Text.empty() && Text.back() == ' ') { Text.pop_back(); }
		Out = Text;
		return true;
	}

	inline std::vector<uint8_t> EncodeMarking(const std::string& Text)
	{
		std::vector<uint8_t> Bytes(12, 0);
		Bytes[0] = 1;
		for (size_t I = 0; I < 11 && I < Text.size(); ++I) { Bytes[1 + I] = static_cast<uint8_t>(Text[I]); }
		return Bytes;
	}

	/** RPRboolean: un ottetto; si accetta anche un intero piu' lungo (qualsiasi byte non zero e' vero). */
	inline bool DecodeBoolean(const std::vector<uint8_t>& Bytes, bool& Out)
	{
		if (Bytes.empty()) { return false; }
		bool bAny = false;
		for (uint8_t B : Bytes) { bAny = bAny || B != 0; }
		Out = bAny;
		return true;
	}

	/** Un enumerato a 32 bit (DamageState...). */
	inline bool DecodeEnum32(const std::vector<uint8_t>& Bytes, uint32_t& Out)
	{
		FDecoder D(Bytes.data(), Bytes.size());
		const uint32_t V = D.U32();
		if (!D.Ok()) { return false; }
		Out = V;
		return true;
	}

	inline std::vector<uint8_t> EncodeEnum32(uint32_t Value)
	{
		std::vector<uint8_t> Bytes;
		FEncoder E(Bytes);
		E.U32(Value);
		return Bytes;
	}

	/**
	 * ArticulatedParameterStruct: il contatore dei cambiamenti (ottetto), la
	 * parte a cui e' attaccata (16 bit), poi la variante: il tipo (32 bit: 0
	 * parte articolata, 1 parte agganciata) e Class + TypeMetric + Value (tre
	 * da 32 bit), o Station (32 bit) + StoreType. Venti byte per elemento.
	 * In RPR la classe e la metrica sono SEPARATE (in DIS sono sommate).
	 */
	struct FArticulatedParameter
	{
		uint8_t Change = 0;
		uint16_t AttachedTo = 0;
		uint32_t Type = 0;
		uint32_t Class = 0, Metric = 0;
		float Value = 0.0f;
		uint32_t Station = 0;
		FEntityKind Store;
	};

	inline bool DecodeArticulatedParameters(const std::vector<uint8_t>& Bytes, std::vector<FArticulatedParameter>& Out)
	{
		FDecoder D(Bytes.data(), Bytes.size());
		const int32_t Count = D.I32();
		if (!D.Ok() || Count < 0 || Count > 1024) { return false; }
		std::vector<FArticulatedParameter> List;
		for (int32_t I = 0; I < Count; ++I)
		{
			D.Align(4);
			FArticulatedParameter P;
			P.Change = D.Octet();
			P.AttachedTo = D.U16();
			P.Type = D.U32();
			if (P.Type == 1)
			{
				P.Station = D.U32();
				DecodeEntityType(D, P.Store);
			}
			else
			{
				P.Class = D.U32();
				P.Metric = D.U32();
				P.Value = D.F32();
			}
			List.push_back(P);
		}
		if (!D.Ok()) { return false; }
		Out = List;
		return true;
	}

	inline std::vector<uint8_t> EncodeArticulatedParameters(const std::vector<FArticulatedParameter>& List)
	{
		std::vector<uint8_t> Bytes;
		FEncoder E(Bytes);
		E.I32(static_cast<int32_t>(List.size()));
		for (const FArticulatedParameter& P : List)
		{
			E.Align(4);
			E.Octet(P.Change);
			E.U16(P.AttachedTo);
			E.U32(P.Type);
			if (P.Type == 1)
			{
				E.U32(P.Station);
				EncodeEntityType(E, P.Store);
			}
			else
			{
				E.U32(P.Class);
				E.U32(P.Metric);
				E.F32(P.Value);
			}
		}
		return Bytes;
	}

	/** Le parti per il rig e i carichi: si passa per il parametro variabile di DIS (gli stessi numeri). */
	inline void PartsFromParameters(const std::vector<FArticulatedParameter>& List, std::vector<Models::FArticulationValue>& OutParts,
		std::vector<Entities::FAttachedStore>& OutStores)
	{
		OutParts.clear();
		OutStores.clear();
		for (const FArticulatedParameter& P : List)
		{
			Dis::FVariableParameter V;
			V.RecordType = static_cast<uint8_t>(P.Type == 1 ? 1 : 0);
			V.ChangeOrDetached = 0;
			V.AttachedTo = P.AttachedTo;
			V.ParameterType = P.Type == 1 ? P.Station : (P.Class + P.Metric);
			V.Value = P.Value;
			V.StoreKind = P.Store;
			Models::FArticulationValue Part;
			Entities::FAttachedStore Store;
			if (Dis::ArticulationFromParameter(V, Part)) { OutParts.push_back(Part); }
			else if (Dis::StoreFromParameter(V, Store)) { OutStores.push_back(Store); }
		}
	}

	/** WorldLocationStruct (3 double) e i vettori (3 float). */
	inline bool DecodeLocation(const std::vector<uint8_t>& Bytes, FEcef& Out)
	{
		FDecoder D(Bytes.data(), Bytes.size());
		const double X = D.F64(), Y = D.F64(), Z = D.F64();
		if (!D.Ok()) { return false; }
		Out = FEcef{ X, Y, Z };
		return true;
	}

	inline bool DecodeVector(const std::vector<uint8_t>& Bytes, FEcef& Out)
	{
		FDecoder D(Bytes.data(), Bytes.size());
		const double X = D.F32(), Y = D.F32(), Z = D.F32();
		if (!D.Ok()) { return false; }
		Out = FEcef{ X, Y, Z };
		return true;
	}

	// =========================================================================
	//  Il traduttore
	// =========================================================================

	class FRprTranslator
	{
	public:
		struct FSettings
		{
			uint32_t SourceId = 0;
			bool bClampGround = true;
			double KeepAliveSeconds = 1.0;
			/**
			 * In HLA un oggetto se ne va con removeObjectInstance. Un federato che
			 * cade senza dimettersi pero' lascia i suoi: dopo tanto silenzio (s) li
			 * si toglie lo stesso. 0: mai.
			 */
			double TimeoutSeconds = 30.0;
		};

		struct FOutput
		{
			std::vector<FEntityUpdate> Updates;
			std::vector<Dis::FFireEvent> Fires;
			std::vector<Dis::FDetonationEvent> Detonations;
			std::vector<std::string> Notes;
		};

		struct FStats
		{
			uint64_t Discovered = 0, Reflections = 0, Removed = 0, TimedOut = 0, Fires = 0, Detonations = 0, BadValues = 0, WithoutSpatial = 0;
		};

		FRprTranslator() = default;
		explicit FRprTranslator(const FSettings& InSettings) : Settings(InSettings) {}

		FSettings& GetSettings() { return Settings; }
		const FStats& Stats() const { return Counters; }
		size_t Objects() const { return Cache.size(); }
		FEntityKey KeyOf(uint64_t Instance) const { return FEntityKey{ Settings.SourceId, Instance }; }

		/** Un oggetto nuovo (discoverObjectInstance): il numero lo sceglie il modulo dell'RTI, il nome e' quello di HLA. */
		void Discover(uint64_t Instance, const std::string& Name, double Now)
		{
			FCache& C = Cache[Instance];
			C.Name = Name;
			C.LastHeard = Now;
			Names[Name] = Instance;
			++Counters.Discovered;
		}

		/** Gli attributi arrivati (reflectAttributeValues): solo quelli cambiati. */
		void Reflect(uint64_t Instance, const FValues& Values, double Now, FOutput& Out)
		{
			++Counters.Reflections;
			FCache& C = Cache[Instance];
			C.LastHeard = Now;
			bool bSpatialNow = false, bExtras = false;
			for (const auto& Pair : Values)
			{
				const std::string& Name = Pair.first;
				const std::vector<uint8_t>& Bytes = Pair.second;
				bool bOk = true;
				bool Flag = false;
				if (Name == Rpr::Spatial) { bOk = DecodeSpatial(Bytes, C.Spatial); bSpatialNow = bOk; C.bHaveSpatial = C.bHaveSpatial || bOk; }
				else if (Name == Rpr::EntityType)
				{
					FDecoder D(Bytes.data(), Bytes.size());
					bOk = DecodeEntityType(D, C.Kind);
					C.bHaveType = C.bHaveType || bOk;
				}
				else if (Name == Rpr::EntityIdentifier) { bOk = DecodeEntityIdentifier(Bytes, C.Id); }
				else if (Name == Rpr::Marking) { bOk = DecodeMarking(Bytes, C.Marking); }
				else if (Name == Rpr::ForceIdentifier) { bOk = !Bytes.empty(); if (bOk) { C.Force = Bytes[0]; } }
				else if (Name == Rpr::DamageState)
				{
					uint32_t Damage = 0;
					bOk = DecodeEnum32(Bytes, Damage);
					if (bOk) { C.Look.Damage = static_cast<uint8_t>(Damage > 3 ? 3 : Damage); bExtras = true; }
				}
				else if (Name == Rpr::ArticulatedParametersArray)
				{
					std::vector<FArticulatedParameter> List;
					bOk = DecodeArticulatedParameters(Bytes, List);
					if (bOk) { PartsFromParameters(List, C.Parts, C.Stores); C.bPartsChanged = true; bExtras = true; }
				}
				else if (DecodeBoolean(Bytes, Flag))
				{
					bExtras = true;
					if (Name == Rpr::EngineSmokeOn) { C.bEngineSmoke = Flag; }
					else if (Name == Rpr::SmokePlumePresent) { C.bSmokePlume = Flag; }
					else if (Name == Rpr::FlamesPresent) { C.Look.bFlames = Flag; }
					else if (Name == Rpr::PowerPlantOn) { C.Look.bEngineOn = Flag; }
					else if (Name == Rpr::LandingLightsOn) { C.Look.bLandingLights = Flag; }
					else if (Name == Rpr::NavigationLightsOn || Name == Rpr::RunningLightsOn) { C.Look.bNavLights = Flag; }
					else if (Name == Rpr::AntiCollisionLightsOn) { C.Look.bAntiCollision = Flag; }
					else if (Name == Rpr::HeadLightsOn) { C.Look.bHeadLights = Flag; }
					else if (Name == Rpr::TailLightsOn) { C.Look.bTailLights = Flag; }
					else if (Name == Rpr::BrakeLightsOn) { C.Look.bBrakeLights = Flag; }
					else { bExtras = false; }
				}
				else { bOk = false; }
				if (!bOk) { ++Counters.BadValues; Note(Out, "attributo '" + Name + "' illeggibile (la codifica del FOM e' quella dell'RPR 2.0?)"); }
			}
			C.Look.bSmoke = C.bEngineSmoke || C.bSmokePlume;
			C.Look.bFrozen = C.Spatial.bFrozen;
			C.Look.bLightsKnown = true;
			if (!C.bHaveSpatial || !C.bHaveType)
			{
				// Senza tipo o posizione non si disegna niente: si aspetta (gli attributi restano).
				++Counters.WithoutSpatial;
				return;
			}
			FEntityUpdate U;
			U.Key = KeyOf(Instance);
			U.ReceivedSeconds = Now;
			if (bSpatialNow || !C.bSent)
			{
				Fill(U, C, Now);
			}
			else if (bExtras)
			{
				U.bHasState = false;
			}
			else
			{
				return;
			}
			U.Appearance = C.Look;
			U.bHasAppearance = true;
			if (C.bPartsChanged || !C.bSent)
			{
				U.Articulations = C.Parts;
				U.bArticulationsComplete = true;
				U.Stores = C.Stores;
				U.bHasStores = true;
				C.bPartsChanged = false;
			}
			C.bSent = true;
			C.LastEmitted = Now;
			Out.Updates.push_back(U);
		}

		/** L'oggetto se ne va (removeObjectInstance). */
		void Remove(uint64_t Instance, double Now, FOutput& Out)
		{
			auto It = Cache.find(Instance);
			if (It == Cache.end()) { return; }
			Names.erase(It->second.Name);
			const bool bWasSent = It->second.bSent;
			Cache.erase(It);
			++Counters.Removed;
			if (!bWasSent) { return; }
			FEntityUpdate U;
			U.Key = KeyOf(Instance);
			U.bRemove = true;
			U.ReceivedSeconds = Now;
			Out.Updates.push_back(U);
		}

		/** Il battito per il registro, e chi tace troppo. */
		void Tick(double Now, FOutput& Out)
		{
			for (auto It = Cache.begin(); It != Cache.end();)
			{
				FCache& C = It->second;
				if (Settings.TimeoutSeconds > 0.0 && Now - C.LastHeard > Settings.TimeoutSeconds)
				{
					if (C.bSent)
					{
						FEntityUpdate U;
						U.Key = KeyOf(It->first);
						U.bRemove = true;
						U.ReceivedSeconds = Now;
						Out.Updates.push_back(U);
					}
					Names.erase(C.Name);
					++Counters.TimedOut;
					It = Cache.erase(It);
					continue;
				}
				if (C.bSent && Now - C.LastEmitted >= Settings.KeepAliveSeconds)
				{
					FEntityUpdate U;
					U.Key = KeyOf(It->first);
					U.bHasState = false;
					U.ReceivedSeconds = Now;
					Out.Updates.push_back(U);
					C.LastEmitted = Now;
				}
				++It;
			}
		}

		/** Un'interazione ricevuta: WeaponFire o MunitionDetonation (le altre si ignorano). */
		void Interaction(const std::string& Class, const FValues& Parameters, double Now, FOutput& Out)
		{
			const bool bFire = Class == Rpr::WeaponFire || Class == "WeaponFire";
			const bool bDetonation = Class == Rpr::MunitionDetonation || Class == "MunitionDetonation";
			if (!bFire && !bDetonation) { return; }
			FEcef Location, Velocity;
			FEntityKind Munition;
			bool bTarget = false;
			FEntityKey Shooter{ Settings.SourceId, 0 }, Target{ Settings.SourceId, 0 };
			const auto Get = [&](const char* Name) -> const std::vector<uint8_t>*
			{
				const auto It = Parameters.find(Name);
				return It == Parameters.end() ? nullptr : &It->second;
			};
			if (const auto* V = Get(bFire ? Rpr::FiringLocation : Rpr::DetonationLocation)) { DecodeLocation(*V, Location); }
			if (const auto* V = Get(bFire ? Rpr::InitialVelocityVector : Rpr::FinalVelocityVector)) { DecodeVector(*V, Velocity); }
			if (const auto* V = Get(Rpr::MunitionType)) { FDecoder D(V->data(), V->size()); DecodeEntityType(D, Munition); }
			if (const auto* V = Get(Rpr::FiringObjectIdentifier)) { Shooter = KeyOfName(*V); }
			if (const auto* V = Get(Rpr::TargetObjectIdentifier))
			{
				Target = KeyOfName(*V);
				bTarget = Target.Native != 0;
			}
			if (bFire)
			{
				Dis::FFireEvent Ev;
				Ev.Shooter = Shooter;
				Ev.Target = Target;
				Ev.bTarget = bTarget;
				Ev.Location = Location;
				Ev.Velocity = Velocity;
				Ev.Munition = Munition;
				if (const auto* V = Get(Rpr::FireControlSolutionRange)) { FDecoder D(V->data(), V->size()); const float R = D.F32(); if (D.Ok()) { Ev.RangeM = R; } }
				Ev.ReceivedSeconds = Now;
				Out.Fires.push_back(Ev);
				++Counters.Fires;
			}
			else
			{
				Dis::FDetonationEvent Ev;
				Ev.Shooter = Shooter;
				Ev.Target = Target;
				Ev.bTarget = bTarget;
				Ev.Location = Location;
				Ev.Velocity = Velocity;
				Ev.Munition = Munition;
				if (const auto* V = Get(Rpr::DetonationResultCode)) { if (!V->empty()) { Ev.Result = (*V)[0]; } }
				Ev.ReceivedSeconds = Now;
				Out.Detonations.push_back(Ev);
				++Counters.Detonations;
			}
		}

	private:
		struct FCache
		{
			std::string Name;
			bool bHaveType = false, bHaveSpatial = false, bSent = false, bPartsChanged = false;
			FEntityKind Kind;
			Dis::FEntityId Id;
			FSpatial Spatial;
			std::string Marking;
			uint8_t Force = 0;
			bool bEngineSmoke = false, bSmokePlume = false;
			Entities::FEntityAppearance Look;
			std::vector<Models::FArticulationValue> Parts;
			std::vector<Entities::FAttachedStore> Stores;
			double LastHeard = 0.0, LastEmitted = 0.0;
		};

		void Fill(FEntityUpdate& U, const FCache& C, double Now) const
		{
			U.Kind = C.Kind;
			U.Label = !C.Marking.empty() ? C.Marking : C.Name;
			U.Force = C.Force <= 3 ? static_cast<Entities::EForce>(C.Force) : Entities::EForce::Other;
			U.Algorithm = Dis::AlgorithmFromDis(C.Spatial.Algorithm);
			U.bClampToGround = Settings.bClampGround && ((C.Kind.Kind == 1 && C.Kind.Domain == 1) || C.Kind.Kind == 3);
			// HLA in ordine di arrivo non ha timestamp: vale l'arrivo.
			U.State.Time = Now;
			U.State.Position = FEcef{ C.Spatial.Location[0], C.Spatial.Location[1], C.Spatial.Location[2] };
			U.State.Orientation = Dis::OrientationFromPsiThetaPhi(C.Spatial.Orientation);
			U.State.Velocity = FEcef{ C.Spatial.Velocity[0], C.Spatial.Velocity[1], C.Spatial.Velocity[2] };
			U.State.AngularVelocity = FEcef{ C.Spatial.AngularVelocity[0], C.Spatial.AngularVelocity[1], C.Spatial.AngularVelocity[2] };
			const FEcef Given{ C.Spatial.Acceleration[0], C.Spatial.Acceleration[1], C.Spatial.Acceleration[2] };
			U.State.Acceleration = Dis::WorldAcceleration(U.Algorithm, Given, U.State.Velocity, U.State.Orientation, U.State.AngularVelocity);
			if (C.Spatial.bFrozen) { U.Algorithm = Entities::EDeadReckoning::Static; }
		}

		/** RTIobjectId (HLAunicodeString, il nome dell'oggetto) -> la chiave; un nome che non conosciamo: 0. */
		FEntityKey KeyOfName(const std::vector<uint8_t>& Bytes) const
		{
			FDecoder D(Bytes.data(), Bytes.size());
			const std::string Name = D.UnicodeString();
			const auto It = D.Ok() ? Names.find(Name) : Names.end();
			return FEntityKey{ Settings.SourceId, It == Names.end() ? 0 : It->second };
		}

		void Note(FOutput& Out, const std::string& Text)
		{
			if (Noted.insert(Text).second) { Out.Notes.push_back(Text); }
		}

		FSettings Settings;
		std::map<uint64_t, FCache> Cache;
		std::map<std::string, uint64_t> Names;
		std::set<std::string> Noted;
		FStats Counters;
	};

	// =========================================================================
	//  Pubblicare
	// =========================================================================

	/** Gli attributi di un'entita' NOSTRA da mandare (updateAttributeValues): tutti, o solo Spatial. */
	inline FValues EncodeEntity(const Entities::FEntityState& Truth, Entities::EDeadReckoning Algorithm, const FEntityKind& Kind,
		const Dis::FEntityId& Id, const std::string& Marking, uint8_t Force, const Entities::FEntityAppearance& Look, bool bAll)
	{
		FValues Values;
		FSpatial S;
		S.Algorithm = static_cast<uint8_t>(Algorithm);
		S.Location[0] = Truth.Position.X; S.Location[1] = Truth.Position.Y; S.Location[2] = Truth.Position.Z;
		const Entities::FEuler Angles = Entities::DisEulerFromOrientation(Truth.Orientation);
		S.Orientation[0] = static_cast<float>(Angles.Yaw);
		S.Orientation[1] = static_cast<float>(Angles.Pitch);
		S.Orientation[2] = static_cast<float>(Angles.Roll);
		S.Velocity[0] = static_cast<float>(Truth.Velocity.X); S.Velocity[1] = static_cast<float>(Truth.Velocity.Y); S.Velocity[2] = static_cast<float>(Truth.Velocity.Z);
		const FEcef A = Dis::DisAcceleration(Algorithm, Truth.Acceleration, Truth.Velocity, Truth.Orientation, Truth.AngularVelocity);
		S.Acceleration[0] = static_cast<float>(A.X); S.Acceleration[1] = static_cast<float>(A.Y); S.Acceleration[2] = static_cast<float>(A.Z);
		S.AngularVelocity[0] = static_cast<float>(Truth.AngularVelocity.X);
		S.AngularVelocity[1] = static_cast<float>(Truth.AngularVelocity.Y);
		S.AngularVelocity[2] = static_cast<float>(Truth.AngularVelocity.Z);
		S.bFrozen = Look.bFrozen;
		Values[Rpr::Spatial] = EncodeSpatial(S);
		if (!bAll) { return Values; }
		std::vector<uint8_t> Type, Identifier;
		FEncoder TypeEncoder(Type);
		EncodeEntityType(TypeEncoder, Kind);
		Values[Rpr::EntityType] = Type;
		FEncoder IdEncoder(Identifier);
		IdEncoder.U16(Id.Site);
		IdEncoder.U16(Id.Application);
		IdEncoder.U16(Id.Entity);
		Values[Rpr::EntityIdentifier] = Identifier;
		Values[Rpr::Marking] = EncodeMarking(Marking);
		Values[Rpr::ForceIdentifier] = std::vector<uint8_t>{ Force };
		Values[Rpr::DamageState] = EncodeEnum32(Look.Damage);
		Values[Rpr::PowerPlantOn] = std::vector<uint8_t>{ static_cast<uint8_t>(Look.bEngineOn ? 1 : 0) };
		return Values;
	}
}
