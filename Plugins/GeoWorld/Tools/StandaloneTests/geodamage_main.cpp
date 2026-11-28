// =============================================================================
//  Test del danno e degli effetti (docs/modelli-design.md, M6), senza Unreal.
//
//  Il danno di serie (lo switch dai nomi, la torretta che vola via), il
//  descrittore ("damage"), il livello dalla salute, gli urti (l'energia
//  contro la robustezza), si sale solo, il livello del protocollo, fumo e
//  fuoco e quanto dura l'incendio. Gli sbuffi (salgono, si allargano,
//  seguono il vento, svaniscono, il ritmo) e i detriti (cadono, rimbalzano,
//  si fermano, girano restando dritti).
// =============================================================================
#include "Models/Damage.h"
#include "Models/Effects.h"
#include "Models/ModelRig.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace GeoWorld::Models;

static int GPassed = 0, GFailed = 0;

static void Check(bool bCondition, const std::string& What, const std::string& Detail = {})
{
	if (bCondition) { ++GPassed; std::printf("  [ ok ] %s%s%s\n", What.c_str(), Detail.empty() ? "" : "  -> ", Detail.c_str()); }
	else { ++GFailed; std::printf("  [FAIL] %s%s%s\n", What.c_str(), Detail.empty() ? "" : "  -> ", Detail.c_str()); }
}

static void Section(const char* Title) { std::printf("\n== %s ==\n", Title); }

static std::string Fmt(const char* Format, double A, double B = 0.0, double C = 0.0, double D = 0.0)
{
	char Buffer[240];
	std::snprintf(Buffer, sizeof(Buffer), Format, A, B, C, D);
	return Buffer;
}

static FModelRig TankRig(int32_t DamageMasks)
{
	FModelRig Rig;
	const char* Names[] = { "scafo", "torretta", "canna" };
	for (int I = 0; I < 3; ++I)
	{
		FRigPart Part;
		Part.Name = Names[I];
		Part.Parent = I - 1;
		Part.bArticulated = I > 0;
		Rig.Parts.push_back(Part);
	}
	FRigSwitch Switch;
	Switch.Name = "Damage";
	Switch.ChildCount = 2;
	Switch.WordsPerMask = 1;
	for (int32_t M = 0; M < DamageMasks; ++M) { Switch.Masks.push_back(1u << std::min(M, 1)); }
	Rig.Switches.push_back(Switch);
	Rig.BoundsMin[0] = -3; Rig.BoundsMin[1] = -1.5; Rig.BoundsMin[2] = 0;
	Rig.BoundsMax[0] = 5; Rig.BoundsMax[1] = 1.5; Rig.BoundsMax[2] = 2.3;
	return Rig;
}

static void TestModel()
{
	Section("Il danno del modello");
	const FModelRig Rig = TankRig(2);
	const FDamageModel M = DefaultDamageModel(Rig);
	Check(M.Switch == 0 && M.Masks[0] == 0 && M.Masks[2] == 0 && M.Masks[3] == 1, "di serie: lo switch 'Damage' dal nome, intatto 0 e distrutto 1");
	const FDamageModel Three = DefaultDamageModel(TankRig(3));
	Check(Three.Masks[1] == 0 && Three.Masks[2] == 1 && Three.Masks[3] == 2, "con tre maschere: medio la seconda, distrutto l'ultima");
	Check(M.Detach.size() == 1 && M.Detach[0] == 1, "la torretta (tenuta, con quel nome) vola via quando e' distrutto");
	Check(M.SmokePoints.size() == 1 && std::fabs(M.SmokePoints[0][2] - 2.3) < 1e-12 && std::fabs(M.SmokePoints[0][0] - 1.0) < 1e-12,
		"il fumo dal centro dell'alto del modello");

	const std::string Text = R"({ "damage": { "switch": "Damage", "masks": [0, 0, 1, 1], "toughness": 80000, "detach": ["torretta", "nessuna", "scafo"],
	  "smoke": [[0, 0, 2.4], [1, 2]], "fire": [[-2, 0, 1.6]], "burn_minutes": 3 } })";
	GeoWorld::Models::Json::FValue Root;
	std::string Error;
	FDamageModel D;
	const bool bParsed = GeoWorld::Models::Json::Parse(Text, Root, Error) && ParseDamageSection(Root["damage"], Rig, D);
	Check(bParsed && D.Masks[2] == 1 && std::fabs(D.ToughnessJ - 80000.0) < 1e-9 && D.Detach.size() == 1 && D.SmokePoints.size() == 1
		&& D.FirePoints.size() == 1 && std::fabs(D.BurnMinutes - 3.0) < 1e-12 && D.Warnings.size() == 3,
		"dal descrittore: maschere, robustezza, parti da staccare (non la radice, non quelle che non ci sono), punti, minuti; 3 avvisi",
		Fmt("%.0f avvisi", static_cast<double>(D.Warnings.size())));
	GeoWorld::Models::Json::FValue Missing;
	FDamageModel None;
	Check(!ParseDamageSection(Missing, Rig, None) && None.Switch == 0, "senza sezione: quello di serie");
	Check(DamageSwitchMask(M, DamageMedium) == 0 && DamageSwitchMask(M, DamageDestroyed) == 1 && DamageSwitchMask(FDamageModel{}, DamageDestroyed) == -1,
		"la maschera per livello (-1 senza switch)");
}

static void TestState()
{
	Section("Lo stato");
	Check(DamageLevelFromHealth({ 1.0, 1.0, 1.0 }) == DamageNone && DamageLevelFromHealth({ 0.8, 1.0, 1.0 }) == DamageLight
		&& DamageLevelFromHealth({ 1.0, 0.0, 1.0 }) == DamageMedium && DamageLevelFromHealth({ 0.4, 1.0, 1.0 }) == DamageMedium
		&& DamageLevelFromHealth({ 0.0, 1.0, 1.0 }) == DamageDestroyed && DamageLevelFromHealth({ 0.3, 0.1, 0.1 }) == DamageDestroyed,
		"il livello dalla salute: la radice conta di piu', una parte persa fa medio");

	// Due auto a 10 m/s (37,5 kJ) su una parte di un mezzo che regge 75 kJ: meta' della parte, un quarto della radice.
	FDamageState S;
	InitDamage(S, 3);
	ApplyImpact(S, 1, 37500.0, 75000.0, 10.0);
	Check(std::fabs(S.Health[1] - 0.5) < 1e-12 && std::fabs(S.Health[0] - 0.75) < 1e-12 && S.Level == DamageLight && S.DestroyedAt < 0.0,
		"un urto di 37,5 kJ su una parte che ne regge 75: meta' della parte, un quarto della radice, danno leggero");
	ApplyImpact(S, 0, 15.0e6, 75000.0, 20.0);
	Check(S.Level == DamageDestroyed && S.Health[0] == 0.0 && std::fabs(S.DestroyedAt - 20.0) < 1e-12, "un aereo nel terreno (15 MJ): distrutto, e da quando");
	S.Health.assign(3, 1.0);
	ApplyImpact(S, 1, 1.0, 75000.0, 30.0);
	Check(S.Level == DamageDestroyed && std::fabs(S.DestroyedAt - 20.0) < 1e-12, "si sale solo: non si ripara da sola");
	RepairDamage(S);
	Check(S.Level == DamageNone && S.DestroyedAt < 0.0 && S.Health[2] == 1.0, "il comando reset ripara");
	SetDamageLevel(S, DamageMedium, 40.0);
	Check(S.Level == DamageMedium && S.Health[0] <= 0.4, "un livello dato a mano abbassa la salute quanto basta");
	FDamageState Empty;
	ApplyImpact(Empty, 5, 10.0, 0.0, 0.0);
	Check(Empty.Health.size() == 1 && Empty.Level == DamageNone, "robustezza 0 o parte che non c'e': niente di strano");
}

static void TestLook()
{
	Section("Come si vede");
	FDamageState S;
	InitDamage(S, 1);
	FDamageLook L = DamageLook(DamageMedium, false, false, S, 10.0, 0.0);
	Check(L.Level == DamageMedium && L.bSmoke && !L.bFire && L.Char > 0.3, "il protocollo dice medio: fumo, niente fuoco, un po' annerito");
	L = DamageLook(DamageNone, true, true, S, 10.0, 0.0);
	Check(L.bFire && L.bSmoke && L.Level == DamageNone, "il protocollo dice fiamme: fuoco e fumo anche se 'intatto'");
	SetDamageLevel(S, DamageDestroyed, 100.0);
	L = DamageLook(DamageNone, false, false, S, 10.0, 100.0 + 300.0);
	const FDamageLook Later = DamageLook(DamageNone, false, false, S, 10.0, 100.0 + 601.0);
	Check(L.bFire && L.SmokeAmount == 1.0 && !Later.bFire && Later.bSmoke && Later.SmokeAmount < 1.0 && Later.Char > 0.8,
		"distrutto da noi: brucia 10 minuti con il fumo fitto, poi fuma soltanto");
	L = DamageLook(DamageDestroyed, false, false, FDamageState{}, 10.0, 0.0);
	Check(L.Level == DamageDestroyed && !L.bFire && L.bSmoke, "distrutto dal protocollo (non sappiamo da quando): fumo, il fuoco solo se lo dice");
}

static void TestPuffs()
{
	Section("Gli sbuffi");
	const FPuffSettings Smoke = SmokeSettings(1.0, 5.0);
	FPuffEmitter E(128, 7);
	const double Source[3] = { 0, 0, 0 }, Up[3] = { 0, 0, 1 }, Wind[3] = { 4, 0, 0 }, Calm[3] = { 0, 0, 0 };
	for (int Frame = 0; Frame < 600; ++Frame) { StepPuffs(E, Smoke, Source, Up, Wind, 1.0 / 30.0, true); }
	const size_t Alive = E.AliveCount();
	const double Expected = Smoke.Rate * Smoke.Life;
	Check(std::fabs(static_cast<double>(Alive) - Expected) <= 2.0, "a regime vivono ritmo x vita sbuffi", Fmt("%.0f (attesi %.0f)", static_cast<double>(Alive), Expected));
	double MeanUp = 0.0, MeanDown = 0.0;
	for (const FPuff& P : E.Puffs) { if (P.bAlive) { MeanUp += P.Position[2] / Alive; MeanDown += P.Position[0] / Alive; } }
	Check(MeanUp > 3.0 && MeanDown > 5.0, "salgono e vanno sottovento", Fmt("su %.1f m, sottovento %.1f m", MeanUp, MeanDown));
	FPuff Young, Old;
	Young.Age = 0.0;
	Old.Age = Smoke.Life * 0.9;
	FPuff Mid;
	Mid.Age = Smoke.Life * 0.1;
	Check(PuffSize(Old, Smoke) > PuffSize(Young, Smoke) * 3.0, "si allargano");
	Check(PuffOpacity(Young, Smoke) == 0.0 && PuffOpacity(Mid, Smoke) > 0.4 && PuffOpacity(Old, Smoke) < 0.02, "compaiono in fretta e svaniscono piano");
	for (int Frame = 0; Frame < 30 * 20; ++Frame) { StepPuffs(E, Smoke, Source, Up, Calm, 1.0 / 30.0, false); }
	Check(E.AliveCount() == 0, "smesso di emettere, in una vita sono spariti tutti");
	FPuffEmitter Small(4, 3);
	for (int Frame = 0; Frame < 300; ++Frame) { StepPuffs(Small, Smoke, Source, Up, Calm, 1.0 / 30.0, true); }
	Check(Small.AliveCount() == 4, "pochi posti: si riusa il piu' vecchio, mai di piu'");
	const FPuffSettings Fitted = FitPuffsToCapacity(Smoke, 24);
	Check(Fitted.Rate * Fitted.Life <= 24.0 + 1e-9 && Fitted.EndSize > Smoke.EndSize, "in 24 posti: meno sbuffi, piu' grandi",
		Fmt("%.1f al secondo, %.1f m", Fitted.Rate, Fitted.EndSize));
	const FPuffSettings Fire = FireSettings(5.0);
	Check(Fire.Glow > 0.0 && Fire.Life < Smoke.Life && Fire.Colour[0] > Fire.Colour[2], "il fuoco: piccolo, veloce, arancio, con la luce propria");
}

static void TestDebris()
{
	Section("I detriti");
	const double Up[3] = { 0, 0, 1 };
	FDebris D;
	D.Position[2] = 10.0;
	double LandedAt = -1.0;
	int Bounces = 0;
	bool bWasAbove = true;
	for (int Frame = 0; Frame < 30 * 20 && !D.bResting; ++Frame)
	{
		StepDebris(D, Up, D.Position[2], 1.0 / 30.0);
		const bool bAbove = D.Position[2] > 1e-6;
		if (bWasAbove && !bAbove) { ++Bounces; if (LandedAt < 0.0) { LandedAt = D.Age; } }
		bWasAbove = bAbove || D.Velocity[2] > 0.0;
	}
	Check(std::fabs(LandedAt - std::sqrt(2.0 * 10.0 / 9.80665)) < 0.05, "cade da 10 m in 1,43 s", Fmt("%.3f s", LandedAt));
	Check(D.bResting && std::fabs(D.Position[2]) < 1e-9, "rimbalza, perde velocita' e si ferma sul terreno", Fmt("%.0f rimbalzi", static_cast<double>(Bounces)));

	FDebris Thrown;
	Thrown.Velocity[0] = 10.0;
	Thrown.Velocity[2] = 8.0;
	Thrown.Spin[2] = 3.0;
	Thrown.Spin[0] = 1.0;
	for (int Frame = 0; Frame < 30 * 30 && !Thrown.bResting; ++Frame) { StepDebris(Thrown, Up, Thrown.Position[2], 1.0 / 30.0); }
	double Orthogonal = 0.0;
	for (int A = 0; A < 3; ++A)
	{
		for (int B = 0; B < 3; ++B)
		{
			double Dot = 0.0;
			for (int I = 0; I < 3; ++I) { Dot += Thrown.Axes[I][A] * Thrown.Axes[I][B]; }
			Orthogonal = std::max(Orthogonal, std::fabs(Dot - (A == B ? 1.0 : 0.0)));
		}
	}
	Check(Thrown.bResting && Thrown.Position[0] > 15.0 && Thrown.Position[0] < 25.0, "lanciato a 10 m/s: vola, rimbalza e scivola finche' si ferma",
		Fmt("a %.1f m", Thrown.Position[0]));
	Check(Orthogonal < 1e-9, "girando i suoi assi restano versori perpendicolari", Fmt("%.1e", Orthogonal));
}

int main()
{
	std::printf("=====================================================\n");
	std::printf(" GeoModels -- il danno e gli effetti (M6)\n");
	std::printf("=====================================================\n");
	TestModel();
	TestState();
	TestLook();
	TestPuffs();
	TestDebris();
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
