// =============================================================================
//  EntityRegistry.h -- Tutte le entita' conosciute. STRATO: C++ PURO.
//
//  Il registro vive sul game thread e basta (docs/fase7-design.md, sezione
//  9): gli adattatori, sui loro thread, traducono e consegnano degli
//  FEntityUpdate in una coda; il subsystem li vuota qui dentro una volta per
//  frame. Nessun lock nel percorso caldo.
//
//  Il registro NON sono gli attori (sezione 11): ci stanno tutte le entita',
//  anche quelle lontane mille chilometri; solo le vicine ricevono un attore,
//  e lo decide lo strato Unreal.
//
//  Il tempo: ogni sorgente ha il suo orologio (FClockSync). Un aggiornamento
//  porta il tempo di simulazione a cui e' vero e il tempo NOSTRO a cui e'
//  arrivato; il registro tiene la corrispondenza, e chi disegna chiede "dove
//  sta adesso" in tempo nostro.
// =============================================================================
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Entities/DeadReckoning.h"
#include "Entities/EntityFrames.h"
#include "Models/ModelDescriptor.h"

namespace GeoWorld::Entities
{
	/** La fazione, quella di DIS: decide il colore di chi non ha un modello. */
	enum class EForce : uint8_t { Other = 0, Friendly = 1, Opposing = 2, Neutral = 3 };

	inline const char* ForceName(EForce Force)
	{
		switch (Force)
		{
		case EForce::Friendly: return "amico";
		case EForce::Opposing: return "avversario";
		case EForce::Neutral: return "neutrale";
		default: return "altro";
		}
	}

	/**
	 * Come appare un'entita' (DIS: i bit di aspetto dell'Entity State; CIGI:
	 * i comandi di componente). Lo usano il danno (M6), le luci e gli effetti
	 * (M7), la termica (M4), le regole procedurali (il rotore gira a motore
	 * acceso).
	 */
	struct FEntityAppearance
	{
		/** 0 nessuno, 1 leggero, 2 medio, 3 distrutto. */
		uint8_t Damage = 0;
		bool bSmoke = false;
		bool bFlames = false;
		bool bEngineOn = true;
		bool bNavLights = false;
		bool bLandingLights = false;
		bool bAntiCollision = false;
		bool bHeadLights = false;
		bool bTailLights = false;
		bool bBrakeLights = false;
		bool bFrozen = false;
		/**
		 * Le luci qui sopra sono del protocollo (DIS: sempre). CIGI le dice
		 * solo se l'host manda il loro componente: finche' non lo fa, le
		 * accende la notte (Visibility.h) anche se il danno o il motore arrivano.
		 */
		bool bLightsKnown = true;
	};

	/** Un carico su una stazione (DIS: i parametri "attached part"): la stazione e il tipo del carico. */
	struct FAttachedStore
	{
		uint32_t Station = 0;
		FEntityKind Kind;
	};

	/**
	 * Un'entita' agganciata a un'altra (CIGI: Entity Control con Attach State
	 * e Parent ID): la sua posa e' relativa a quella della madre, negli assi
	 * del CORPO della madre (X avanti, Y destra, Z giu', metri) e con gli
	 * angoli di Eulero 3-2-1 (radianti) rispetto al corpo della madre.
	 */
	struct FAttachment
	{
		bool bAttached = false;
		FEntityKey Parent;
		FEcef Offset;
		FEuler Relative;
	};

	/** Un messaggio di un adattatore: gia' tradotto nella forma canonica. */
	struct FEntityUpdate
	{
		FEntityKey Key;
		FEntityKind Kind;
		/** Il nome da scrivere sopra (il nominativo, la sigla). */
		std::string Label;
		/** L'indice di modello di CIGI (il database dell'IG); -1 nessuno. */
		int32_t ModelId = -1;
		EForce Force = EForce::Other;
		FEntityState State;
		EDeadReckoning Algorithm = EDeadReckoning::Other;
		/**
		 * La quota della posizione e' sul LIVELLO DEL MARE (il geoide), non
		 * sull'ellissoide: va alzata dell'ondulazione del punto (sezione 10).
		 * Lo dichiara la sorgente: non si indovina.
		 */
		bool bAboveSeaLevel = false;
		/** Va appoggiata al terreno: la quota la decide chi disegna (CIGI, i veicoli). */
		bool bClampToGround = false;
		/** L'entita' se ne va. */
		bool bRemove = false;
		/** Quando e' arrivato, nel tempo NOSTRO (secondi monotòni). */
		double ReceivedSeconds = 0.0;

		/**
		 * False: il messaggio NON porta lo stato (posizione, assetto), solo altro
		 * (le articolazioni di un pacchetto CIGI a parte, l'aspetto). Vale solo
		 * per un'entita' che il registro conosce gia'.
		 */
		bool bHasState = true;
		/** Le articolazioni (gradi e metri, convenzione di DIS). Complete: sostituiscono tutte quelle di prima (DIS); se no si aggiornano una a una (CIGI). */
		std::vector<Models::FArticulationValue> Articulations;
		bool bArticulationsComplete = false;
		/** I carichi sulle stazioni (se bHasStores: sostituiscono quelli di prima). */
		std::vector<FAttachedStore> Stores;
		bool bHasStores = false;
		FEntityAppearance Appearance;
		bool bHasAppearance = false;
		FAttachment Attach;
		bool bHasAttach = false;
	};

	/** Un'entita' nel registro. */
	struct FEntityRecord
	{
		FEntityKey Key;
		FEntityKind Kind;
		std::string Label;
		int32_t ModelId = -1;
		EForce Force = EForce::Other;
		bool bClampToGround = false;
		FEntityTrack Track;
		/** L'ultimo messaggio, nel tempo nostro: per chi tace troppo a lungo. */
		double LastHeardSeconds = 0.0;
		uint64_t Updates = 0;
		/** Messaggi scartati perche' piu' vecchi dell'ultimo (arrivati in disordine). */
		uint64_t Late = 0;
		std::vector<Models::FArticulationValue> Articulations;
		std::vector<FAttachedStore> Stores;
		FEntityAppearance Appearance;
		/** Il protocollo manda le luci (DIS; CIGI con il componente delle luci). Se no, le accende la notte. */
		bool bAppearanceKnown = false;
		FAttachment Attach;
	};

	enum class EApplyResult : uint8_t { Created, Updated, Removed, Ignored };

	class FEntityRegistry
	{
	public:
		FTrackSettings Settings;

		/**
		 * L'ondulazione del geoide (metri) in un punto: serve alle sorgenti con
		 * le quote sul livello del mare. Vuota: nessuna correzione (e il
		 * subsystem lo dice a schermo).
		 */
		std::function<double(const Core::FGeodetic&)> GeoidUndulation;

		EApplyResult Apply(const FEntityUpdate& Update)
		{
			if (Update.bRemove)
			{
				return Records.erase(Update.Key) > 0 ? EApplyResult::Removed : EApplyResult::Ignored;
			}
			if (!Update.bHasState)
			{
				// Solo il resto (articolazioni, aspetto, carichi, aggancio): per chi c'e' gia'.
				auto Known = Records.find(Update.Key);
				if (Known == Records.end()) { return EApplyResult::Ignored; }
				MergeExtras(Known->second, Update);
				Known->second.LastHeardSeconds = Update.ReceivedSeconds;
				return EApplyResult::Updated;
			}

			FClockSync& Clock = Clocks[Update.Key.Source];
			Clock.Observe(Update.State.Time, Update.ReceivedSeconds);
			const double Now = Clock.SimNow(Update.ReceivedSeconds);

			FEntityState State = Update.State;
			if (Update.bAboveSeaLevel && GeoidUndulation)
			{
				State.Position = RaiseAlongNormal(State.Position, GeoidUndulation(Core::EcefToGeodetic(State.Position, Core::WGS84)));
			}

			auto Found = Records.find(Update.Key);
			const bool bNew = Found == Records.end();
			FEntityRecord& Record = bNew ? Records[Update.Key] : Found->second;
			if (!bNew && Record.Track.HasState())
			{
				const double Previous = Record.Track.Last().Time;
				if (State.Time < Previous - 1.0)
				{
					// Molto piu' indietro: la simulazione e' ripartita. Si ricomincia.
					Record.Track = FEntityTrack{};
				}
				else if (State.Time < Previous)
				{
					// Un pacchetto arrivato in disordine: quello che abbiamo e' piu' nuovo.
					++Record.Late;
					Record.LastHeardSeconds = Update.ReceivedSeconds;
					return EApplyResult::Ignored;
				}
			}

			Record.Key = Update.Key;
			Record.Kind = Update.Kind;
			if (!Update.Label.empty()) { Record.Label = Update.Label; }
			Record.ModelId = Update.ModelId;
			Record.Force = Update.Force;
			Record.bClampToGround = Update.bClampToGround;
			Record.LastHeardSeconds = Update.ReceivedSeconds;
			++Record.Updates;
			Record.Track.Update(State, Update.Algorithm, Now, Settings);
			MergeExtras(Record, Update);
			return bNew ? EApplyResult::Created : EApplyResult::Updated;
		}

		/** Le articolazioni, l'aspetto, i carichi, l'aggancio di un messaggio nel record. */
		static void MergeExtras(FEntityRecord& Record, const FEntityUpdate& Update)
		{
			if (Update.bArticulationsComplete) { Record.Articulations = Update.Articulations; }
			else
			{
				for (const Models::FArticulationValue& V : Update.Articulations)
				{
					bool bFound = false;
					for (Models::FArticulationValue& Old : Record.Articulations)
					{
						if (Old.Source == V.Source && Old.Id == V.Id && Old.Name == V.Name && Old.Motion == V.Motion && Old.bRate == V.bRate)
						{
							Old = V;
							bFound = true;
						}
					}
					if (!bFound) { Record.Articulations.push_back(V); }
				}
			}
			if (Update.bHasStores) { Record.Stores = Update.Stores; }
			if (Update.bHasAppearance) { Record.Appearance = Update.Appearance; Record.bAppearanceKnown = Update.Appearance.bLightsKnown; }
			if (Update.bHasAttach) { Record.Attach = Update.Attach; }
		}

		/** Chi tace da piu' di TimeoutSeconds se ne va (il battito di DIS). Restituisce chi. */
		std::vector<FEntityKey> Expire(double NowSeconds, double TimeoutSeconds)
		{
			std::vector<FEntityKey> Gone;
			for (auto It = Records.begin(); It != Records.end();)
			{
				if (NowSeconds - It->second.LastHeardSeconds > TimeoutSeconds)
				{
					Gone.push_back(It->first);
					It = Records.erase(It);
				}
				else
				{
					++It;
				}
			}
			return Gone;
		}

		/** Tutte quelle di una sorgente (che si e' fermata). */
		std::vector<FEntityKey> RemoveSource(uint32_t Source)
		{
			std::vector<FEntityKey> Gone;
			for (auto It = Records.begin(); It != Records.end();)
			{
				if (It->first.Source == Source) { Gone.push_back(It->first); It = Records.erase(It); }
				else { ++It; }
			}
			Clocks.erase(Source);
			return Gone;
		}

		const FEntityRecord* Find(const FEntityKey& Key) const
		{
			const auto It = Records.find(Key);
			return It == Records.end() ? nullptr : &It->second;
		}

		/**
		 * Dove disegnarla adesso (NowSeconds: il tempo nostro). Un'entita'
		 * agganciata sta dove la mette la madre: la posa della madre adesso,
		 * piu' lo spostamento negli assi del suo corpo.
		 */
		FDrawnPose PoseAt(const FEntityRecord& Record, double NowSeconds, int32_t Depth = 0) const
		{
			if (Record.Attach.bAttached && Depth < 8)
			{
				if (const FEntityRecord* Parent = Find(Record.Attach.Parent))
				{
					const FDrawnPose ParentPose = PoseAt(*Parent, NowSeconds, Depth + 1);
					FDrawnPose Pose = ParentPose;
					Pose.Position = ParentPose.Position + ParentPose.Orientation.Rotate(Record.Attach.Offset);
					Pose.TruthPosition = Pose.Position;
					Pose.Orientation = (ParentPose.Orientation * FQuatD::FromMatrix(MatrixFromEuler(Record.Attach.Relative))).Normalized();
					Pose.BlendRemaining = 0.0;
					return Pose;
				}
			}
			const auto Clock = Clocks.find(Record.Key.Source);
			const double SimNow = Clock == Clocks.end() ? Record.Track.Last().Time : Clock->second.SimNow(NowSeconds);
			return Record.Track.Evaluate(SimNow, Settings);
		}

		const FClockSync* ClockOf(uint32_t Source) const
		{
			const auto It = Clocks.find(Source);
			return It == Clocks.end() ? nullptr : &It->second;
		}

		template <typename FunctionType>
		void ForEach(FunctionType&& Function) const
		{
			for (const auto& Pair : Records) { Function(Pair.second); }
		}

		size_t Num() const { return Records.size(); }
		void Clear() { Records.clear(); Clocks.clear(); }

	private:
		std::unordered_map<FEntityKey, FEntityRecord, FEntityKeyHash> Records;
		std::unordered_map<uint32_t, FClockSync> Clocks;
	};
}
