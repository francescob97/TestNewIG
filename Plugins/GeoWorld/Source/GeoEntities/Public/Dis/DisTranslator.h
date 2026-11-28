// =============================================================================
//  DisTranslator.h -- Dalle PDU di DIS al registro, e i colpi. STRATO: C++ PURO.
//
//  Entity State -> FEntityUpdate, la forma canonica (EntityState.h):
//
//   - la chiave: (sorgente DIS, sito:applicazione:entita' in 48 bit);
//   - la posizione e la velocita' sono gia' ECEF; l'orientamento sono gli
//     angoli psi, theta, phi rispetto agli assi ECEF (la trappola 2:
//     OrientationFromDisEuler);
//   - l'algoritmo di estrapolazione ha gli stessi numeri di EDeadReckoning;
//     l'accelerazione canonica e' nel MONDO: per gli algoritmi negli assi del
//     corpo si riporta nel mondo, a = R (ab + w x vb) (il teorema del
//     trasporto: DeadReckoning.h fa il contrario);
//   - l'aspetto (32 bit) -> FEntityAppearance; "disattivata" -> se ne va;
//   - i parametri variabili: le parti articolate (angoli in RADIANTI ->
//     gradi, la z in giu' -> in su) e i carichi sulle stazioni. DIS manda la
//     lista intera ogni volta: sostituisce quella di prima.
//
//  IL TEMPO: ogni simulatore (sito:applicazione) ha il suo orologio, e il suo
//  timestamp riparte ogni ora (FHourUnwrapper). Per ognuno si stima lo
//  scarto con il nostro (FClockSync) e il tempo dello stato si porta nel
//  NOSTRO orologio: per il registro tutte le entita' DIS hanno un tempo solo.
//
//  IL BATTITO: un simulatore DIS rimanda le entita' ferme ogni 5 s; se ne
//  vanno dopo 12 s di silenzio (2,4 volte il battito, lo standard). Il
//  registro le toglierebbe dopo 5: il traduttore gli manda un battito vuoto
//  ogni secondo per chi e' vivo, e il "rimuovi" dopo 12 s.
//
//  Fire e Detonation diventano eventi (chi, dove, che munizione, l'esito).
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "Dis/DisPdu.h"
#include "Entities/DeadReckoning.h"
#include "Entities/EntityFrames.h"
#include "Entities/EntityRegistry.h"
#include "Models/ModelDescriptor.h"

namespace GeoWorld::Dis
{
	using Core::FEcef;
	using Entities::FEntityKey;
	using Entities::FEntityUpdate;
	using Entities::FQuatD;

	// =========================================================================
	//  L'aspetto
	// =========================================================================

	/** I 32 bit dell'aspetto -> quello che sappiamo disegnare. Le luci dipendono dal dominio (terra, aria, mare). */
	inline Entities::FEntityAppearance AppearanceFromBits(uint32_t Bits, const FEntityKind& Kind)
	{
		Entities::FEntityAppearance A;
		A.Damage = static_cast<uint8_t>((Bits & Appearance::DamageMask) >> Appearance::DamageShift);
		A.bSmoke = (Bits & Appearance::SmokeMask) != 0;
		A.bFlames = (Bits & Appearance::Flaming) != 0;
		A.bFrozen = (Bits & Appearance::Frozen) != 0;
		A.bEngineOn = (Bits & Appearance::PowerPlantOn) != 0;
		A.bLightsKnown = true;
		const bool bPlatform = Kind.Kind == 1;
		if (bPlatform && Kind.Domain == 1)
		{
			A.bHeadLights = (Bits & Appearance::Light12) != 0;
			A.bTailLights = (Bits & Appearance::Light13) != 0;
			A.bBrakeLights = (Bits & Appearance::Light14) != 0;
		}
		else if (bPlatform && Kind.Domain == 2)
		{
			A.bLandingLights = (Bits & Appearance::Light12) != 0;
			A.bNavLights = (Bits & Appearance::Light13) != 0;
			A.bAntiCollision = (Bits & Appearance::Light14) != 0;
		}
		else if (bPlatform && (Kind.Domain == 3 || Kind.Domain == 4))
		{
			A.bNavLights = (Bits & Appearance::Light13) != 0;
		}
		return A;
	}

	/** Il contrario (per chi pubblica): quello che c'e' nell'aspetto, nei bit del dominio. */
	inline uint32_t BitsFromAppearance(const Entities::FEntityAppearance& A, const FEntityKind& Kind)
	{
		uint32_t Bits = (static_cast<uint32_t>(std::min<uint8_t>(A.Damage, 3)) << Appearance::DamageShift);
		if (A.bSmoke) { Bits |= 1u << Appearance::SmokeShift; }
		if (A.bFlames) { Bits |= Appearance::Flaming; }
		if (A.bFrozen) { Bits |= Appearance::Frozen; }
		if (A.bEngineOn) { Bits |= Appearance::PowerPlantOn; }
		if (Kind.Kind == 1 && Kind.Domain == 1)
		{
			if (A.bHeadLights) { Bits |= Appearance::Light12; }
			if (A.bTailLights) { Bits |= Appearance::Light13; }
			if (A.bBrakeLights) { Bits |= Appearance::Light14; }
		}
		else if (Kind.Kind == 1 && Kind.Domain == 2)
		{
			if (A.bLandingLights) { Bits |= Appearance::Light12; }
			if (A.bNavLights) { Bits |= Appearance::Light13; }
			if (A.bAntiCollision) { Bits |= Appearance::Light14; }
		}
		else if (Kind.Kind == 1 && A.bNavLights)
		{
			Bits |= Appearance::Light13;
		}
		return Bits;
	}

	// =========================================================================
	//  I parametri variabili
	// =========================================================================

	/** Le metriche che sono angoli (azimut, elevazione, rotazione, e le loro velocita'): in radianti. */
	inline bool IsAngularMetric(uint32_t Metric) { return Metric >= 11 && Metric <= 16; }

	/**
	 * Una parte articolata -> un valore per il rig (gradi e metri, la z in su,
	 * Articulation.h). False se non e' una parte articolata o la metrica non e'
	 * un asse.
	 */
	inline bool ArticulationFromParameter(const FVariableParameter& P, Models::FArticulationValue& Out)
	{
		if (P.RecordType != 0) { return false; }
		const uint32_t Metric = P.ParameterType & 31u;
		Models::FArticulationValue V;
		V.Source = Models::EArticulationSource::Dis;
		V.Id = P.ParameterType & ~31u;
		if (V.Id == 0 || !Models::DisMetricToMotion(Metric, V.Motion, V.bRate)) { return false; }
		double Value = P.Value;
		if (IsAngularMetric(Metric)) { Value *= Core::RadToDeg; }
		// Gli assi delle entita' di DIS: x avanti, y destra, z GIU'.
		if (V.Motion == Models::EMotion::Z) { Value = -Value; }
		V.Value = Value;
		Out = V;
		return true;
	}

	/** Un carico su una stazione. False se non e' una parte agganciata, se e' staccata o la stazione e' vuota. */
	inline bool StoreFromParameter(const FVariableParameter& P, Entities::FAttachedStore& Out)
	{
		if (P.RecordType != 1 || P.ChangeOrDetached != 0) { return false; }
		const FEntityKind Empty;
		if (P.StoreKind == Empty) { return false; }
		Out.Station = P.ParameterType;
		Out.Kind = P.StoreKind;
		return true;
	}

	/** Il contrario di ArticulationFromParameter (per chi pubblica, e i test). */
	inline FVariableParameter ParameterFromArticulation(uint32_t ClassAndMetric, double ValueDegOrMetres)
	{
		FVariableParameter P;
		P.RecordType = 0;
		P.ParameterType = ClassAndMetric;
		const uint32_t Metric = ClassAndMetric & 31u;
		double Value = ValueDegOrMetres;
		Models::EMotion Motion;
		bool bRate = false;
		if (Models::DisMetricToMotion(Metric, Motion, bRate) && Motion == Models::EMotion::Z) { Value = -Value; }
		if (IsAngularMetric(Metric)) { Value *= Core::DegToRad; }
		P.Value = static_cast<float>(Value);
		return P;
	}

	// =========================================================================
	//  Il moto
	// =========================================================================

	/** Le EDeadReckoning hanno i numeri di DIS; fuori da 1..9 "altro" (estrapolato come FPW). */
	inline Entities::EDeadReckoning AlgorithmFromDis(uint8_t Algorithm)
	{
		return (Algorithm >= 1 && Algorithm <= 9) ? static_cast<Entities::EDeadReckoning>(Algorithm) : Entities::EDeadReckoning::Other;
	}

	/** L'accelerazione di DIS (corpo o mondo secondo l'algoritmo) -> quella canonica, nel mondo. */
	inline FEcef WorldAcceleration(Entities::EDeadReckoning Algorithm, const FEcef& Given, const FEcef& Velocity, const FQuatD& Orientation,
		const FEcef& AngularVelocity)
	{
		if (!Entities::UsesBodyAxes(Algorithm)) { return Given; }
		const FEcef BodyVelocity = Orientation.Conjugate().Rotate(Velocity);
		return Orientation.Rotate(Given + Entities::Cross(AngularVelocity, BodyVelocity));
	}

	/** Il contrario: l'accelerazione canonica -> quella da mandare per l'algoritmo. */
	inline FEcef DisAcceleration(Entities::EDeadReckoning Algorithm, const FEcef& World, const FEcef& Velocity, const FQuatD& Orientation,
		const FEcef& AngularVelocity)
	{
		if (!Entities::UsesBodyAxes(Algorithm)) { return World; }
		const FQuatD Inverse = Orientation.Conjugate();
		const FEcef BodyVelocity = Inverse.Rotate(Velocity);
		return Inverse.Rotate(World) - Entities::Cross(AngularVelocity, BodyVelocity);
	}

	inline FQuatD OrientationFromPsiThetaPhi(const float (&Angles)[3])
	{
		return Entities::OrientationFromDisEuler(Entities::FEuler{ Angles[0], Angles[1], Angles[2] });
	}

	// =========================================================================
	//  Gli eventi
	// =========================================================================

	/** Un'entita' "nessuna": 0:0:0, o tutti 65535 (TARGET_ID_UNKNOWN e simili). */
	inline bool IsNoEntity(const FEntityId& Id)
	{
		return (Id.Site == 0 && Id.Application == 0 && Id.Entity == 0) || (Id.Site == 0xFFFF && Id.Application == 0xFFFF && Id.Entity == 0xFFFF);
	}

	struct FFireEvent
	{
		FEntityKey Shooter;
		bool bTarget = false;
		FEntityKey Target;
		FEntityId Event;
		FEcef Location;
		FEcef Velocity;
		FEntityKind Munition;
		double RangeM = 0.0;
		double ReceivedSeconds = 0.0;
	};

	struct FDetonationEvent
	{
		FEntityKey Shooter;
		bool bTarget = false;
		FEntityKey Target;
		FEntityId Event;
		FEcef Location;
		FEcef Velocity;
		FEntityKind Munition;
		uint8_t Result = 0;
		double ReceivedSeconds = 0.0;
	};

	/** Il nome di alcuni esiti di una detonazione (l'enumerazione di DIS). */
	inline const char* DetonationResultName(uint8_t Result)
	{
		switch (Result)
		{
		case 0: return "altro";
		case 1: return "colpita l'entita'";
		case 2: return "colpita in modo vicino";
		case 3: return "al suolo";
		case 4: return "al suolo, vicino";
		case 5: return "detonazione";
		case 6: return "nessuna detonazione (inesplosa)";
		case 9: return "in aria";
		default: return "";
		}
	}

	// =========================================================================
	//  Il traduttore
	// =========================================================================

	class FTranslator
	{
	public:
		struct FSettings
		{
			uint32_t SourceId = 0;
			/** L'esercitazione da ascoltare; 0: tutte. */
			uint8_t Exercise = 0;
			/** Le nostre entita' (quelle che pubblichiamo): tornano in broadcast, si saltano. 0:0 = nessuna. */
			uint16_t OwnSite = 0, OwnApplication = 0;
			/** Falso: i timestamp si ignorano (simulatori che li mandano sbagliati) e vale l'arrivo. */
			bool bUseTimestamps = true;
			/** I veicoli di terra e le persone si appoggiano al NOSTRO terreno (il loro simulatore ne ha un altro). */
			bool bClampGround = true;
			/** Dopo quanto silenzio un'entita' se ne va (lo standard: 12 s). */
			double TimeoutSeconds = 12.0;
			/** Ogni quanto ricordare al registro chi e' vivo. */
			double KeepAliveSeconds = 1.0;
		};

		struct FOutput
		{
			std::vector<FEntityUpdate> Updates;
			std::vector<FFireEvent> Fires;
			std::vector<FDetonationEvent> Detonations;
			std::vector<std::string> Notes;
		};

		struct FStats
		{
			uint64_t Pdus = 0, EntityStates = 0, EntityStateUpdates = 0, Fires = 0, Detonations = 0;
			uint64_t OtherTypes = 0, OtherExercise = 0, Own = 0, UnknownUpdates = 0, Removed = 0, TimedOut = 0;
		};

		FTranslator() = default;
		explicit FTranslator(const FSettings& InSettings) : Settings(InSettings) {}

		FSettings& GetSettings() { return Settings; }
		const FSettings& GetSettings() const { return Settings; }
		const FStats& Stats() const { return Counters; }
		size_t ActiveEntities() const { return Cache.size(); }
		size_t Senders() const { return Clocks.size(); }
		FEntityKey KeyOf(const FEntityId& Id) const { return FEntityKey{ Settings.SourceId, Id.Packed() }; }

		/** Una PDU, arrivata al tempo nostro Now. */
		void Process(const FPdu& Pdu, double Now, FOutput& Out)
		{
			++Counters.Pdus;
			if (Settings.Exercise != 0 && Pdu.Header.Exercise != Settings.Exercise) { ++Counters.OtherExercise; return; }
			switch (Pdu.Header.Type)
			{
			case PduType::EntityState: ApplyEntityState(Pdu.EntityState, Now, Out); break;
			case PduType::EntityStateUpdate: ApplyEntityStateUpdate(Pdu.EntityStateUpdate, Now, Out); break;
			case PduType::Fire: ApplyFire(Pdu.Fire, Now, Out); break;
			case PduType::Detonation: ApplyDetonation(Pdu.Detonation, Now, Out); break;
			default:
				++Counters.OtherTypes;
				break;
			}
		}

		/** Il battito e il silenzio: da chiamare spesso (anche senza PDU). */
		void Tick(double Now, FOutput& Out)
		{
			for (auto It = Cache.begin(); It != Cache.end();)
			{
				FCache& C = It->second;
				if (Now - C.LastHeard > Settings.TimeoutSeconds)
				{
					FEntityUpdate U;
					U.Key = FEntityKey{ Settings.SourceId, It->first };
					U.bRemove = true;
					U.ReceivedSeconds = Now;
					Out.Updates.push_back(U);
					++Counters.TimedOut;
					It = Cache.erase(It);
					continue;
				}
				if (Now - C.LastEmitted >= Settings.KeepAliveSeconds)
				{
					FEntityUpdate U;
					U.Key = FEntityKey{ Settings.SourceId, It->first };
					U.bHasState = false;
					U.ReceivedSeconds = Now;
					Out.Updates.push_back(U);
					C.LastEmitted = Now;
				}
				++It;
			}
		}

		/** Dimentica tutto. */
		void Reset()
		{
			const FSettings Kept = Settings;
			*this = FTranslator(Kept);
		}

	private:
		struct FCache
		{
			FEntityKind Kind;
			std::string Label;
			Entities::EForce Force = Entities::EForce::Other;
			Entities::EDeadReckoning Algorithm = Entities::EDeadReckoning::Other;
			FEcef AngularVelocity;
			double LastHeard = 0.0;
			double LastEmitted = 0.0;
		};

		struct FClock
		{
			Entities::FHourUnwrapper Hours;
			Entities::FClockSync Sync;
		};

		bool IsOwn(const FEntityId& Id)
		{
			if ((Settings.OwnSite != 0 || Settings.OwnApplication != 0) && Id.Site == Settings.OwnSite && Id.Application == Settings.OwnApplication)
			{
				++Counters.Own;
				return true;
			}
			return false;
		}

		/** Il tempo dello stato nel NOSTRO orologio. */
		double StateTime(const FEntityId& Id, uint32_t Timestamp, double Now)
		{
			if (!Settings.bUseTimestamps) { return Now; }
			FClock& Clock = Clocks[(static_cast<uint32_t>(Id.Site) << 16) | Id.Application];
			const double Sim = Clock.Hours.UnwrapRaw(Timestamp);
			Clock.Sync.Observe(Sim, Now);
			return Sim + Clock.Sync.OffsetSeconds();
		}

		static Entities::EForce ForceFromDis(uint8_t Force)
		{
			return Force <= 3 ? static_cast<Entities::EForce>(Force) : Entities::EForce::Other;
		}

		bool Clamped(const FEntityKind& Kind) const
		{
			return Settings.bClampGround && ((Kind.Kind == 1 && Kind.Domain == 1) || Kind.Kind == 3);
		}

		static void Parameters(const std::vector<FVariableParameter>& List, FEntityUpdate& U)
		{
			U.bArticulationsComplete = true;
			U.bHasStores = true;
			for (const FVariableParameter& P : List)
			{
				Models::FArticulationValue V;
				Entities::FAttachedStore S;
				if (ArticulationFromParameter(P, V)) { U.Articulations.push_back(V); }
				else if (StoreFromParameter(P, S)) { U.Stores.push_back(S); }
			}
		}

		void Remove(uint64_t Native, double Now, FOutput& Out)
		{
			if (Cache.erase(Native) == 0) { return; }
			FEntityUpdate U;
			U.Key = FEntityKey{ Settings.SourceId, Native };
			U.bRemove = true;
			U.ReceivedSeconds = Now;
			Out.Updates.push_back(U);
			++Counters.Removed;
		}

		void ApplyEntityState(const FEntityStatePdu& E, double Now, FOutput& Out)
		{
			++Counters.EntityStates;
			if (IsOwn(E.Id)) { return; }
			const uint64_t Native = E.Id.Packed();
			if ((E.Appearance & Appearance::Deactivated) != 0) { Remove(Native, Now, Out); return; }
			FCache& C = Cache[Native];
			C.Kind = E.Kind;
			C.Label = E.Marking.empty() ? E.Id.Text() : E.Marking;
			C.Force = ForceFromDis(E.Force);
			C.Algorithm = AlgorithmFromDis(E.DeadReckoning.Algorithm);
			C.AngularVelocity = FEcef{ E.DeadReckoning.AngularVelocity[0], E.DeadReckoning.AngularVelocity[1], E.DeadReckoning.AngularVelocity[2] };
			C.LastHeard = Now;
			C.LastEmitted = Now;

			FEntityUpdate U;
			U.Key = KeyOf(E.Id);
			U.Kind = E.Kind;
			U.Label = C.Label;
			U.Force = C.Force;
			U.Algorithm = C.Algorithm;
			U.ReceivedSeconds = Now;
			U.bClampToGround = Clamped(E.Kind);
			U.State.Time = StateTime(E.Id, E.Header.Timestamp, Now);
			U.State.Position = FEcef{ E.Location[0], E.Location[1], E.Location[2] };
			U.State.Orientation = OrientationFromPsiThetaPhi(E.Orientation);
			U.State.Velocity = FEcef{ E.Velocity[0], E.Velocity[1], E.Velocity[2] };
			U.State.AngularVelocity = C.AngularVelocity;
			const FEcef Given{ E.DeadReckoning.Acceleration[0], E.DeadReckoning.Acceleration[1], E.DeadReckoning.Acceleration[2] };
			U.State.Acceleration = WorldAcceleration(C.Algorithm, Given, U.State.Velocity, U.State.Orientation, C.AngularVelocity);
			U.Appearance = AppearanceFromBits(E.Appearance, E.Kind);
			U.bHasAppearance = true;
			Parameters(E.Parameters, U);
			Out.Updates.push_back(U);
		}

		void ApplyEntityStateUpdate(const FEntityStateUpdatePdu& E, double Now, FOutput& Out)
		{
			++Counters.EntityStateUpdates;
			if (IsOwn(E.Id)) { return; }
			const uint64_t Native = E.Id.Packed();
			auto Found = Cache.find(Native);
			if (Found == Cache.end())
			{
				// Senza il tipo non si sa che cosa disegnare: si aspetta il primo Entity State.
				++Counters.UnknownUpdates;
				return;
			}
			if ((E.Appearance & Appearance::Deactivated) != 0) { Remove(Native, Now, Out); return; }
			FCache& C = Found->second;
			C.LastHeard = Now;
			C.LastEmitted = Now;
			FEntityUpdate U;
			U.Key = KeyOf(E.Id);
			U.Kind = C.Kind;
			U.Label = C.Label;
			U.Force = C.Force;
			U.Algorithm = C.Algorithm;
			U.ReceivedSeconds = Now;
			U.bClampToGround = Clamped(C.Kind);
			U.State.Time = StateTime(E.Id, E.Header.Timestamp, Now);
			U.State.Position = FEcef{ E.Location[0], E.Location[1], E.Location[2] };
			U.State.Orientation = OrientationFromPsiThetaPhi(E.Orientation);
			U.State.Velocity = FEcef{ E.Velocity[0], E.Velocity[1], E.Velocity[2] };
			// L'aggiornamento non porta l'estrapolazione: le velocita' angolari dell'ultimo Entity State, nessuna accelerazione.
			U.State.AngularVelocity = C.AngularVelocity;
			U.Appearance = AppearanceFromBits(E.Appearance, C.Kind);
			U.bHasAppearance = true;
			Parameters(E.Parameters, U);
			Out.Updates.push_back(U);
		}

		void ApplyFire(const FFirePdu& F, double Now, FOutput& Out)
		{
			++Counters.Fires;
			if (IsOwn(F.Shooter)) { return; }
			FFireEvent Ev;
			Ev.Shooter = KeyOf(F.Shooter);
			Ev.bTarget = !IsNoEntity(F.Target);
			Ev.Target = KeyOf(F.Target);
			Ev.Event = F.Event;
			Ev.Location = FEcef{ F.Location[0], F.Location[1], F.Location[2] };
			Ev.Velocity = FEcef{ F.Velocity[0], F.Velocity[1], F.Velocity[2] };
			Ev.Munition = F.Descriptor.Munition;
			Ev.RangeM = F.Range;
			Ev.ReceivedSeconds = Now;
			Out.Fires.push_back(Ev);
		}

		void ApplyDetonation(const FDetonationPdu& D, double Now, FOutput& Out)
		{
			++Counters.Detonations;
			if (IsOwn(D.Shooter)) { return; }
			FDetonationEvent Ev;
			Ev.Shooter = KeyOf(D.Shooter);
			Ev.bTarget = !IsNoEntity(D.Target);
			Ev.Target = KeyOf(D.Target);
			Ev.Event = D.Event;
			Ev.Location = FEcef{ D.Location[0], D.Location[1], D.Location[2] };
			Ev.Velocity = FEcef{ D.Velocity[0], D.Velocity[1], D.Velocity[2] };
			Ev.Munition = D.Descriptor.Munition;
			Ev.Result = D.Result;
			Ev.ReceivedSeconds = Now;
			Out.Detonations.push_back(Ev);
		}

		FSettings Settings;
		std::map<uint64_t, FCache> Cache;
		std::map<uint32_t, FClock> Clocks;
		FStats Counters;
	};
}
