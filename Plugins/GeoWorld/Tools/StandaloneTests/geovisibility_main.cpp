// =============================================================================
//  Test delle luci, della visibilita', dell'assetto e degli effetti del moto
//  (docs/modelli-design.md, M7), senza Unreal.
// =============================================================================
#include "Models/Effects.h"
#include "Models/ModelRig.h"
#include "Models/Visibility.h"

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

static const FEntityLight* FindKind(const FLightModel& M, ELightKind Kind)
{
	for (const FEntityLight& L : M.Lights) { if (L.Kind == Kind) { return &L; } }
	return nullptr;
}

static void TestLights()
{
	Section("Le luci");
	const double Min[3] = { -7, -5, 0 }, Max[3] = { 8, 5, 3 };
	const FLightModel Plane = DefaultLights(1, 2, Min, Max);
	const FEntityLight* Left = FindKind(Plane, ELightKind::NavLeft);
	const FEntityLight* Right = FindKind(Plane, ELightKind::NavRight);
	const FEntityLight* Tail = FindKind(Plane, ELightKind::NavTail);
	Check(Left && Right && Tail && Left->Position[1] == -5 && Left->Colour[0] > 0.9 && Right->Position[1] == 5 && Right->Colour[1] > 0.9
		&& Tail->Position[0] == -7 && Tail->Colour[2] > 0.9, "un aereo: rossa a SINISTRA (y negativo), verde a destra, bianca in coda");
	const FEntityLight* Landing = FindKind(Plane, ELightKind::Landing);
	Check(Landing && Landing->bCastLight && FindKind(Plane, ELightKind::Beacon) && FindKind(Plane, ELightKind::Strobe), "l'anticollisione, i flash, i fari di atterraggio (che illuminano)");
	const FLightModel Car = DefaultLights(1, 1, Min, Max);
	const FEntityLight* Head = FindKind(Car, ELightKind::Head);
	const FEntityLight* Back = FindKind(Car, ELightKind::Tail);
	Check(Head && Back && Head->Position[0] == 8 && Back->Position[0] == -7 && Back->Colour[0] > Back->Colour[2] && Head->bCastLight,
		"un veicolo: fari bianchi davanti, rosse dietro");
	const FLightModel Ship = DefaultLights(1, 3, Min, Max);
	Check(FindKind(Ship, ELightKind::Masthead) && FindKind(Ship, ELightKind::NavLeft) && FindKind(Ship, ELightKind::NavRight), "una nave: testa d'albero e luci di via");
	Check(DefaultLights(3, 1, Min, Max).Lights.empty(), "una persona: nessuna");

	FLightSwitches All;
	All.bNavigation = All.bAntiCollision = All.bLanding = true;
	const FEntityLight* Beacon = FindKind(Plane, ELightKind::Beacon);
	int OnCount = 0;
	for (int Step = 0; Step < 1000; ++Step) { OnCount += IsLightOn(*Beacon, All, Step * 0.001) ? 1 : 0; }
	Check(std::abs(OnCount - 150) <= 1, "l'anticollisione lampeggia: 0,15 s accesa ogni secondo", Fmt("%.0f ms su 1000", OnCount));
	Check(IsLightOn(*Left, All, 0.3) && !IsLightOn(*Left, FLightSwitches{}, 0.3), "la navigazione e' fissa, ma solo se il suo gruppo e' acceso");
	const FLightSwitches Night = NightLightSwitches(true, false), Day = NightLightSwitches(false, true);
	Check(Night.bNavigation && Night.bHead && !Night.bLanding && !Day.bNavigation && Day.bAntiCollision && !Day.bLanding && NightLightSwitches(true, true).bLanding,
		"senza protocollo: di notte navigazione e fari; l'anticollisione sempre; l'atterraggio di notte da bassi e lenti");

	const std::string Text = R"([ { "kind": "nav_left", "position": [0, -5.2, 1.1] },
	  { "kind": "beacon", "position": [1, 0, 3], "flash": [2.0, 0.5, 0.25], "colour": [1, 0.5, 0] },
	  { "kind": "landing", "position": [6, 0, 0.5] }, { "kind": "laser", "position": [0, 0, 0] }, { "kind": "head" } ])";
	Json::FValue Root;
	std::string Error;
	FLightModel D;
	const bool bParsed = Json::Parse(Text, Root, Error) && ParseLightSection(Root, D);
	Check(bParsed && D.Lights.size() == 3 && D.Warnings.size() == 2 && D.Lights[1].FlashPeriod == 2.0 && D.Lights[1].FlashOffset == 0.25
		&& D.Lights[1].Colour[1] == 0.5 && D.Lights[2].bCastLight, "dal descrittore: le luci, il lampeggio, il colore; 2 voci sbagliate");

	FModelRig Rig;
	FRigPart Root0;
	Root0.Name = "radice";
	Rig.Parts.push_back(Root0);
	FRigLight Point;
	Point.P[0] = 1; Point.P[1] = 2; Point.P[2] = 3;
	Point.Rgba[0] = 255; Point.Rgba[1] = 128; Point.Rgba[2] = 0;
	Rig.Lights.push_back(Point);
	FLightModel WithPoints;
	AddModelLightPoints(Rig, WithPoints);
	Check(WithPoints.Lights.size() == 1 && WithPoints.Lights[0].Position[2] == 3 && std::fabs(WithPoints.Lights[0].Colour[1] - 0.252) < 0.01,
		"i punti luce del modello, con il loro colore (sRGB portato in lineare)");
}

static void TestVisibility()
{
	Section("Da lontano");
	const double Px = ProjectedPixels(15.0, 20000.0, 60.0, 1080.0);
	Check(Px > 0.6 && Px < 0.8, "un aereo di 15 m a 20 km con 60 gradi su 1080 righe: meno di un pixel", Fmt("%.2f pixel", Px));
	const double D = MinimumPixelDiameter(20000.0, 60.0, 1080.0, 3.0);
	Check(std::fabs(ProjectedPixels(D, 20000.0, 60.0, 1080.0) - 3.0) < 1e-9 && D > 60.0, "il puntino di 3 pixel a 20 km: una sessantina di metri", Fmt("%.1f m", D));
	Check(ProjectedPixels(15.0, 200.0, 60.0, 1080.0) > 50.0, "a 200 m e' grande");
}

static void TestAttitude()
{
	Section("L'assetto");
	double H = 0, Pitch = 0, Roll = 0;
	const double Flat[4] = { 100, 100, 100, 100 };
	GroundPlane(Flat, 2.0, 1.0, H, Pitch, Roll);
	Check(H == 100 && Pitch == 0 && Roll == 0, "in piano: quota, beccheggio e rollio zero");
	// Davanti 1 m piu' alto su 4 m di passo: 14 gradi.
	const double Uphill[4] = { 101, 101, 100, 100 };
	GroundPlane(Uphill, 2.0, 1.0, H, Pitch, Roll);
	Check(std::fabs(Pitch - 14.036) < 0.01 && std::fabs(Roll) < 1e-12 && std::fabs(H - 100.5) < 1e-12, "in salita (1 m su 4): il muso su di 14 gradi", Fmt("%.3f", Pitch));
	// La destra piu' alta di 0,5 m su 2 m di carreggiata: rollio NEGATIVO (e' la sinistra che va giu').
	const double Side[4] = { 100, 100.5, 100, 100.5 };
	GroundPlane(Side, 2.0, 1.0, H, Pitch, Roll);
	Check(std::fabs(Roll + 14.036) < 0.01 && std::fabs(Pitch) < 1e-12, "la destra piu' alta: rollio negativo (DIS: positivo e' la destra in giu')", Fmt("%.3f", Roll));
	// Una buca sotto una ruota sola: i minimi quadrati la dividono.
	const double Hole[4] = { 100, 100, 100, 99.6 };
	GroundPlane(Hole, 2.0, 1.0, H, Pitch, Roll);
	Check(Pitch > 0.0 && Roll > 0.0 && std::fabs(H - 99.9) < 1e-12, "una buca dietro a destra: un po' di muso su e un po' di destra giu'");
	Check(ContrailForms(-45.0) && !ContrailForms(-30.0), "la scia sotto i -40 gradi, non a -30");
}

static void TestMotionEffects()
{
	Section("Gli effetti del moto");
	Check(DustSettings(2.0, 5.0, 0.0).Rate == 0.0 && DustSettings(20.0, 5.0, 0.0).Rate > 6.0 && DustSettings(20.0, 5.0, 1.0).Rate == 0.0,
		"la polvere: niente da fermi, tanta a 70 all'ora, niente sul bagnato");
	Check(WakeSettings(0.5, 50.0).Rate == 0.0 && WakeSettings(10.0, 50.0).Rate > 2.0, "la scia di una nave: solo se va");
	const FPuffSettings Trail = ContrailSettings(15.0), Exhaust = ExhaustSettings(4.5);
	Check(Trail.Life > 30.0 && Trail.Rise == 0.0 && Trail.EndSize > 20.0 && Exhaust.Opacity < 0.2, "la scia di condensazione lunga e larga; lo scarico tenue");
	// Una scia dietro un aereo a 200 m/s: gli sbuffi restano dove sono nati (la scia e' una riga).
	FPuffEmitter E(64, 9);
	const double Up[3] = { 0, 0, 1 }, Calm[3] = { 0, 0, 0 };
	for (int Frame = 0; Frame < 300; ++Frame)
	{
		const double Source[3] = { 200.0 * Frame / 30.0, 0, 10000 };
		StepPuffs(E, FitPuffsToCapacity(Trail, 64), Source, Up, Calm, 1.0 / 30.0, true);
	}
	double MinX = 1e30, MaxX = -1e30;
	for (const FPuff& P : E.Puffs) { if (P.bAlive) { MinX = std::min(MinX, P.Position[0]); MaxX = std::max(MaxX, P.Position[0]); } }
	Check(MaxX - MinX > 1500.0, "dietro un aereo a 200 m/s, in 10 s la scia e' lunga quasi 2 km", Fmt("%.0f m", MaxX - MinX));
}

int main()
{
	std::printf("=====================================================\n");
	std::printf(" GeoModels -- luci, visibilita', assetto, effetti (M7)\n");
	std::printf("=====================================================\n");
	TestLights();
	TestVisibility();
	TestAttitude();
	TestMotionEffects();
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
