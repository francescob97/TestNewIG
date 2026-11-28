// =============================================================================
//  Damage.h -- Il danno di un'entita'. STRATO: C++ PURO.
//
//  docs/modelli-design.md, sezione 8. Due ingressi:
//    - il PROTOCOLLO: DIS dice il livello (nessuno, leggero, medio,
//      distrutto), il fumo e le fiamme nei bit di aspetto;
//    - i nostri EVENTI: un urto (M5) toglie "salute" alle parti che si
//      toccano, in proporzione all'energia; un comando.
//  Lo STATO: per parte una salute da 1 a 0, per l'entita' un livello. Si
//  sale solo (un'entita' non si ripara da sola: lo fa il comando "reset").
//  Il livello che si vede e' il peggiore fra il protocollo e il nostro.
//
//  Le USCITE (FDamageLook e il descrittore):
//    - lo SWITCH del danno del modello (molti OpenFlight hanno "damage" con
//      la versione intatta e quella distrutta), con una maschera per livello;
//    - il materiale che si annerisce (bruciato);
//    - il FUMO (dal livello medio) e il FUOCO (distrutto, per qualche minuto,
//      o quando il protocollo lo dice), da punti del modello;
//    - le parti che VOLANO VIA quando e' distrutto (la torretta del carro):
//      diventano detriti (Effects.h);
//    - il CALORE: il fuoco scalda le zone termiche (Thermal.h).
//
//  Il descrittore ("damage"), coordinate del rig:
//
//    "damage": { "switch": "danno", "masks": [0, 0, 1, 1], "toughness": 80000,
//                "detach": ["torretta"], "smoke": [[0, 0, 2.4]], "fire": [[-2, 0, 1.6]],
//                "burn_minutes": 10 }
//
//  Senza: lo switch dai nomi ("damage", "danno", "destroy", "distrutt"), la
//  torretta che vola via, fumo e fuoco dall'alto del modello.
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "Models/Json.h"
#include "Models/ModelRig.h"

namespace GeoWorld::Models
{
	/** I livelli di DIS: 0 nessuno, 1 leggero, 2 medio, 3 distrutto. */
	constexpr int32_t DamageNone = 0, DamageLight = 1, DamageMedium = 2, DamageDestroyed = 3;

	inline const char* DamageLevelName(int32_t Level)
	{
		switch (Level)
		{
		case DamageLight: return "leggero";
		case DamageMedium: return "medio";
		case DamageDestroyed: return "distrutto";
		default: return "intatto";
		}
	}

	struct FDamageModel
	{
		/** Lo switch del danno (-1: nessuno) e la sua maschera per livello. */
		int32_t Switch = -1;
		int32_t Masks[4] = { 0, 0, 0, 1 };
		/** Quanti joule portano una parte da 1 a 0 (0: dalla massa, 50 J/kg). */
		double ToughnessJ = 0.0;
		/** Le parti che volano via quando l'entita' e' distrutta. */
		std::vector<int32_t> Detach;
		/** I punti (nella radice: avanti, destra, alto; m) da cui escono fumo e fuoco. */
		std::vector<std::array<double, 3>> SmokePoints, FirePoints;
		/** Quanto brucia dopo essere stata distrutta, minuti. */
		double BurnMinutes = 10.0;
		bool bFromDescriptor = false;
		std::vector<std::string> Warnings;
	};

	namespace DamageDetail
	{
		inline bool NameHas(const std::string& Name, std::initializer_list<const char*> Words)
		{
			const std::string Lower = LowerCaseCopy(Name);
			for (const char* W : Words) { if (Lower.find(W) != std::string::npos) { return true; } }
			return false;
		}

		/** Le maschere di serie per uno switch di N maschere: intatto la prima, distrutto l'ultima, medio la seconda se ce ne sono tre. */
		inline void DefaultMasks(int32_t Count, int32_t Out[4])
		{
			const int32_t Last = std::max(0, Count - 1);
			Out[0] = 0;
			Out[1] = 0;
			Out[2] = Count >= 3 ? 1 : 0;
			Out[3] = Last;
		}
	}

	/** Il danno di serie di un modello: lo switch dai nomi, la torretta che vola via, fumo e fuoco dall'alto. */
	inline FDamageModel DefaultDamageModel(const FModelRig& Rig)
	{
		using namespace DamageDetail;
		FDamageModel M;
		for (size_t I = 0; I < Rig.Switches.size(); ++I)
		{
			if (!Rig.Switches[I].bSequence && NameHas(Rig.Switches[I].Name, { "damage", "danno", "destroy", "distrutt" }))
			{
				M.Switch = static_cast<int32_t>(I);
				DefaultMasks(Rig.Switches[I].MaskCount(), M.Masks);
				break;
			}
		}
		for (size_t I = 1; I < Rig.Parts.size(); ++I)
		{
			if (Rig.Parts[I].bArticulated && NameHas(Rig.Parts[I].Name, { "turret", "torrett" })) { M.Detach.push_back(static_cast<int32_t>(I)); }
		}
		// Fumo e fuoco: dal centro, sull'alto del modello (il fuoco un po' piu' in basso).
		const double Cx = 0.5 * (Rig.BoundsMin[0] + Rig.BoundsMax[0]), Cy = 0.5 * (Rig.BoundsMin[1] + Rig.BoundsMax[1]);
		M.SmokePoints.push_back({ Cx, Cy, Rig.BoundsMax[2] });
		M.FirePoints.push_back({ Cx, Cy, Rig.BoundsMin[2] + 0.7 * (Rig.BoundsMax[2] - Rig.BoundsMin[2]) });
		return M;
	}

	/** La sezione "damage" del descrittore: quello che non dice resta di serie. False se non c'e'. */
	inline bool ParseDamageSection(const Json::FValue& Section, const FModelRig& Rig, FDamageModel& Out)
	{
		Out = DefaultDamageModel(Rig);
		if (!Section.IsObject()) { return false; }
		Out.bFromDescriptor = true;
		const auto FindPart = [&Rig](const std::string& Name) -> int32_t
		{
			const std::string Wanted = LowerCaseCopy(Name);
			for (size_t I = 0; I < Rig.Parts.size(); ++I) { if (LowerCaseCopy(Rig.Parts[I].Name) == Wanted) { return static_cast<int32_t>(I); } }
			return -1;
		};
		if (Section["switch"].IsString())
		{
			Out.Switch = Rig.FindSwitch(Section["switch"].String);
			if (Out.Switch < 0) { Out.Warnings.push_back("damage: lo switch '" + Section["switch"].String + "' non c'e'"); }
			else { DamageDetail::DefaultMasks(Rig.Switches[static_cast<size_t>(Out.Switch)].MaskCount(), Out.Masks); }
		}
		const Json::FValue& Masks = Section["masks"];
		if (Masks.IsArray())
		{
			if (Masks.Size() != 4) { Out.Warnings.push_back("damage: 'masks' vuole 4 numeri (intatto, leggero, medio, distrutto)"); }
			for (size_t I = 0; I < 4 && I < Masks.Size(); ++I) { Out.Masks[I] = static_cast<int32_t>(std::max<int64_t>(0, Masks[I].IndexOr(0))); }
		}
		Out.ToughnessJ = std::max(0.0, Section["toughness"].NumberOr(0.0));
		Out.BurnMinutes = std::max(0.0, Section["burn_minutes"].NumberOr(Out.BurnMinutes));
		if (Section["detach"].IsArray())
		{
			Out.Detach.clear();
			const Json::FValue& List = Section["detach"];
			for (size_t I = 0; I < List.Size(); ++I)
			{
				const int32_t Part = FindPart(List[I].StringOr(""));
				if (Part > 0) { Out.Detach.push_back(Part); }
				else { Out.Warnings.push_back("damage: la parte '" + List[I].StringOr("") + "' da staccare non c'e' (o e' la radice)"); }
			}
		}
		for (const char* Key : { "smoke", "fire" })
		{
			const Json::FValue& List = Section[Key];
			if (!List.IsArray()) { continue; }
			std::vector<std::array<double, 3>>& Points = std::string(Key) == "smoke" ? Out.SmokePoints : Out.FirePoints;
			Points.clear();
			for (size_t I = 0; I < List.Size(); ++I)
			{
				const Json::FValue& P = List[I];
				if (!P.IsArray() || P.Size() != 3) { Out.Warnings.push_back(std::string("damage: un punto di '") + Key + "' vuole [x, y, z]"); continue; }
				Points.push_back({ P[0].NumberOr(0.0), P[1].NumberOr(0.0), P[2].NumberOr(0.0) });
			}
		}
		return true;
	}

	struct FDamageState
	{
		/** Per parte, 1 integra, 0 distrutta. */
		std::vector<double> Health;
		/** Il livello nostro (urti, comandi). */
		int32_t Level = DamageNone;
		/** Quando e' diventata distrutta (s; < 0 mai): il fuoco dura BurnMinutes da li'. */
		double DestroyedAt = -1.0;
	};

	inline void InitDamage(FDamageState& State, size_t PartCount)
	{
		if (State.Health.size() != std::max<size_t>(1, PartCount)) { State.Health.assign(std::max<size_t>(1, PartCount), 1.0); }
	}

	/**
	 * Il livello dalla salute: la radice (lo scafo, la fusoliera) conta di
	 * piu', una parte persa fa almeno "medio". Distrutta: radice a zero, o in
	 * media sotto un quinto.
	 */
	inline int32_t DamageLevelFromHealth(const std::vector<double>& Health)
	{
		if (Health.empty()) { return DamageNone; }
		double Sum = 0.0, Worst = 1.0;
		for (const double H : Health) { Sum += H; Worst = std::min(Worst, H); }
		const double Root = Health[0], Average = Sum / static_cast<double>(Health.size());
		if (Root <= 0.0 || Average < 0.2) { return DamageDestroyed; }
		if (Root < 0.5 || Worst <= 0.0) { return DamageMedium; }
		if (Root < 0.85 || Worst < 0.6) { return DamageLight; }
		return DamageNone;
	}

	inline void RaiseDamageLevel(FDamageState& State, int32_t Level, double Now)
	{
		State.Level = std::max(State.Level, std::clamp(Level, DamageNone, DamageDestroyed));
		if (State.Level == DamageDestroyed && State.DestroyedAt < 0.0) { State.DestroyedAt = Now; }
	}

	/**
	 * Un urto di EnergyJ sulla parte Part: la parte perde E/T di salute, la
	 * radice la meta' (l'urto passa allo scafo). T: quanti joule portano una
	 * parte da 1 a 0.
	 */
	inline void ApplyImpact(FDamageState& State, int32_t Part, double EnergyJ, double ToughnessJ, double Now)
	{
		if (State.Health.empty()) { State.Health.assign(1, 1.0); }
		const double Loss = ToughnessJ > 0.0 ? std::max(0.0, EnergyJ) / ToughnessJ : 0.0;
		const size_t Hit = Part >= 0 && static_cast<size_t>(Part) < State.Health.size() ? static_cast<size_t>(Part) : 0;
		State.Health[Hit] = std::max(0.0, State.Health[Hit] - Loss);
		if (Hit != 0) { State.Health[0] = std::max(0.0, State.Health[0] - 0.5 * Loss); }
		RaiseDamageLevel(State, DamageLevelFromHealth(State.Health), Now);
	}

	/** Un livello dato da un comando: la salute scende quanto basta per quel livello. */
	inline void SetDamageLevel(FDamageState& State, int32_t Level, double Now)
	{
		if (State.Health.empty()) { State.Health.assign(1, 1.0); }
		static const double RootFor[4] = { 1.0, 0.75, 0.4, 0.0 };
		const int32_t L = std::clamp(Level, DamageNone, DamageDestroyed);
		State.Health[0] = std::min(State.Health[0], RootFor[L]);
		RaiseDamageLevel(State, L, Now);
	}

	inline void RepairDamage(FDamageState& State)
	{
		std::fill(State.Health.begin(), State.Health.end(), 1.0);
		State.Level = DamageNone;
		State.DestroyedAt = -1.0;
	}

	/** Come si vede adesso. */
	struct FDamageLook
	{
		int32_t Level = DamageNone;
		bool bSmoke = false;
		bool bFire = false;
		/** Quanto fumo (0..1) e quanto annerito (0..1). */
		double SmokeAmount = 0.0;
		double Char = 0.0;
	};

	/**
	 * Il livello e' il peggiore fra il protocollo e il nostro. Fumo dal
	 * medio (o se il protocollo lo dice), fitto mentre brucia; fuoco
	 * quando il protocollo lo dice, o per BurnMinutes dopo la distruzione.
	 */
	inline FDamageLook DamageLook(int32_t ProtocolLevel, bool bProtocolSmoke, bool bProtocolFlames, const FDamageState& State, double BurnMinutes, double Now)
	{
		FDamageLook Look;
		Look.Level = std::max(std::clamp(ProtocolLevel, DamageNone, DamageDestroyed), State.Level);
		const bool bBurning = Look.Level == DamageDestroyed && State.DestroyedAt >= 0.0 && Now - State.DestroyedAt < BurnMinutes * 60.0;
		Look.bFire = bProtocolFlames || bBurning;
		Look.bSmoke = bProtocolSmoke || Look.bFire || Look.Level >= DamageMedium;
		Look.SmokeAmount = Look.bFire ? 1.0 : (Look.Level >= DamageDestroyed ? 0.6 : (Look.bSmoke ? 0.4 : 0.0));
		static const double CharFor[4] = { 0.0, 0.15, 0.4, 0.85 };
		Look.Char = CharFor[Look.Level];
		return Look;
	}

	/** La maschera dello switch del danno per un livello (-1 se il modello non ha lo switch). */
	inline int32_t DamageSwitchMask(const FDamageModel& Model, int32_t Level)
	{
		return Model.Switch < 0 ? -1 : Model.Masks[std::clamp(Level, DamageNone, DamageDestroyed)];
	}
}
