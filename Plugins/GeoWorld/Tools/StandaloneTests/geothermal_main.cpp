// =============================================================================
//  Test della termica delle entita' (docs/modelli-design.md, M4), senza Unreal.
//
//  Le formule del mondo (sole, cielo, suolo, convezione, recupero), il passo
//  implicito (stato stazionario, stabilita' con passi lunghi, convergenza),
//  e gli effetti che un sensore IR deve vedere: la vernice scura al sole piu'
//  calda della chiara; di notte con il cielo sereno un mezzo spento PIU'
//  FREDDO dell'aria; il motore che si scalda in minuti e si raffredda in
//  decine di minuti, fermo al termostato; il vento che raffredda; il
//  pennacchio a 1500 gradi; la nave tenuta dall'acqua. E poi il
//  descrittore ("thermal"), le zone delle parti, i falsi colori.
// =============================================================================
#include "Models/ModelData.h"
#include "Models/ModelRig.h"
#include "Models/Thermal.h"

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

static double C2K(double C) { return C + ThermalConstants::ZeroCelsiusK; }
static double K2C(double K) { return K - ThermalConstants::ZeroCelsiusK; }

/** Una zona sola, passiva: una lastra di vernice su un mezzo fermo. */
static FThermalModel Plate(double Absorptance)
{
	FThermalModel M;
	FThermalZone Z;
	Z.Name = "lastra";
	Z.Capacity = 2.0e5;
	Z.Area = 10.0;
	Z.Absorptance = Absorptance;
	Z.TopFraction = 0.5;
	M.Zones.push_back(Z);
	return M;
}

static double Steady(const FThermalModel& M, const FThermalEnvironment& Env, const FThermalInputs& In, size_t Zone = 0)
{
	FThermalState S;
	SoakThermal(M, Env, In, S);
	return S.TemperatureK[Zone];
}

static void TestWorld()
{
	Section("Il mondo: sole, cielo, suolo, aria");
	const FSolarFlux Noon = SolarFlux(60.0, 0.0);
	Check(Noon.DirectNormal > 850.0 && Noon.DirectNormal < 1000.0, "il sole a 60 gradi, sereno: 850..1000 W/m2 diretti", Fmt("%.0f W/m2", Noon.DirectNormal));
	const FSolarFlux Low = SolarFlux(5.0, 0.0);
	Check(Low.DirectNormal < Noon.DirectNormal * 0.6 && Low.DirectNormal > 100.0, "a 5 gradi l'aria lo spegne molto (piu' massa d'aria)", Fmt("%.0f W/m2", Low.DirectNormal));
	const FSolarFlux Night = SolarFlux(-10.0, 0.0);
	Check(Night.DirectNormal == 0.0 && Night.Global() == 0.0, "di notte niente sole");
	const FSolarFlux Grey = SolarFlux(60.0, 1.0);
	Check(Grey.DirectNormal == 0.0 && std::fabs(Grey.Global() / Noon.Global() - 0.28 * Noon.DirectNormal * Noon.SinAltitude / Noon.Global()) < 1e-9,
		"coperto: niente diretto, il diffuso e' il 28% del sereno", Fmt("%.0f W/m2", Grey.Global()));
	Check(std::fabs(SkyTemperatureK(288.15, 0.0) - 270.0) < 0.5, "cielo sereno con 15 gradi d'aria: -3 (Swinbank)", Fmt("%.1f C", K2C(SkyTemperatureK(288.15, 0.0))));
	Check(std::fabs(SkyTemperatureK(288.15, 1.0) - 286.15) < 1e-9, "cielo coperto: 2 gradi sotto l'aria");
	const double Half = SkyTemperatureK(288.15, 0.5);
	Check(Half > SkyTemperatureK(288.15, 0.0) && Half < 286.15, "mezzo coperto: in mezzo", Fmt("%.1f C", K2C(Half)));
	Check(GroundTemperatureK(288.15, Noon, 0.0) > 288.15 + 8.0, "il suolo al sole e' piu' caldo dell'aria", Fmt("+%.1f", GroundTemperatureK(288.15, Noon, 0.0) - 288.15));
	Check(std::fabs(GroundTemperatureK(288.15, Night, 0.0) - 285.15) < 1e-9 && std::fabs(GroundTemperatureK(288.15, Night, 1.0) - 288.15) < 1e-9,
		"di notte: 3 gradi sotto con il sereno, all'aria con il coperto");
	Check(std::fabs(ConvectionCoefficient(4.999999) - ConvectionCoefficient(5.0)) < 1e-4 && ConvectionCoefficient(0.0) == 5.7,
		"la convezione: 5,7 da fermo, continua a 5 m/s", Fmt("%.2f W/m2K a 5 m/s", ConvectionCoefficient(5.0)));
	Check(ConvectionCoefficient(20.0) > ConvectionCoefficient(10.0) && ConvectionCoefficient(10.0) > ConvectionCoefficient(5.0), "e cresce con l'aria che passa");
	Check(std::fabs(RecoveryTemperatureK(250.0, 300.0) - 250.0 - 38.06) < 0.01, "a 300 m/s l'aria ferma sulla pelle si scalda di 38 gradi",
		Fmt("+%.2f", RecoveryTemperatureK(250.0, 300.0) - 250.0));
}

static void TestSolver()
{
	Section("Il passo implicito");
	const FThermalModel Car = DefaultThermalModel(1, 1, 4.5);
	FThermalEnvironment Env;
	Env.AirK = C2K(15.0);
	Env.SunAltitudeDeg = 40.0;
	FThermalInputs In;
	In.bEngineOn = true;
	FThermalState Soaked;
	SoakThermal(Car, Env, In, Soaked);
	FThermalState Big;
	Big.TemperatureK.assign(Car.Zones.size(), Env.AirK);
	StepThermal(Car, Env, In, 1.0e9, Big);
	double Diff = 0.0;
	for (size_t I = 0; I < Car.Zones.size(); ++I) { Diff = std::max(Diff, std::fabs(Big.TemperatureK[I] - Soaked.TemperatureK[I])); }
	Check(Diff < 0.05, "un passo lunghissimo arriva allo stato stazionario", Fmt("%.4f K", Diff));

	// Stazionario vuol dire stazionario: un passo da li' non cambia niente.
	FThermalState Again = Soaked;
	StepThermal(Car, Env, In, 1.0, Again);
	Diff = 0.0;
	for (size_t I = 0; I < Car.Zones.size(); ++I) { Diff = std::max(Diff, std::fabs(Again.TemperatureK[I] - Soaked.TemperatureK[I])); }
	Check(Diff < 0.01, "dallo stato stazionario un passo non si muove", Fmt("%.4f K", Diff));

	// Passi lunghi: niente oscillazioni, niente sorpassi (implicito).
	FThermalState Cold;
	Cold.TemperatureK.assign(Car.Zones.size(), Env.AirK);
	FThermalState Long = Cold;
	StepThermal(Car, Env, In, 3600.0, Long);
	bool bBetween = true;
	for (size_t I = 0; I < Car.Zones.size(); ++I)
	{
		const double Lo = std::min(Cold.TemperatureK[I], Soaked.TemperatureK[I]) - 0.01, Hi = std::max(Cold.TemperatureK[I], Soaked.TemperatureK[I]) + 0.01;
		bBetween = bBetween && Long.TemperatureK[I] >= Lo && Long.TemperatureK[I] <= Hi;
	}
	Check(bBetween, "un passo di un'ora resta fra la partenza e l'arrivo (nessun sorpasso)");

	// Il passo non conta (quasi): 10 minuti a 1 s o a 10 s.
	FThermalState Fine = Cold, Coarse = Cold;
	for (int T = 0; T < 600; ++T) { StepThermal(Car, Env, In, 1.0, Fine); }
	for (int T = 0; T < 60; ++T) { StepThermal(Car, Env, In, 10.0, Coarse); }
	Diff = 0.0;
	for (size_t I = 0; I < Car.Zones.size(); ++I) { Diff = std::max(Diff, std::fabs(Fine.TemperatureK[I] - Coarse.TemperatureK[I])); }
	Check(Diff < 1.0, "10 minuti a passi di 1 s o di 10 s: meno di un grado", Fmt("%.3f K", Diff));

	// Il bilancio: nello stato stazionario di una lastra la potenza che entra e' quella che esce.
	FThermalModel P = Plate(0.7);
	P.Zones[0].Power = 500.0;
	FThermalEnvironment Dark;
	Dark.AirK = C2K(10.0);
	Dark.CloudCover = 1.0;
	FThermalInputs Still;
	Still.bEngineOn = true;
	const double T = Steady(P, Dark, Still);
	const double Sky = SkyTemperatureK(Dark.AirK, 1.0), Ground = GroundTemperatureK(Dark.AirK, SolarFlux(-90.0, 1.0), 1.0);
	const double Out = 0.9 * ThermalConstants::StefanBoltzmann * 10.0 * (std::pow(T, 4.0) - 0.75 * std::pow(Sky, 4.0) - 0.25 * std::pow(Ground, 4.0))
		+ 5.7 * 10.0 * (T - Dark.AirK);
	Check(std::fabs(Out - 500.0) < 0.5, "stato stazionario: escono (irraggiamento + convezione) i 500 W che entrano", Fmt("%.2f W", Out));
}

static void TestEffects()
{
	Section("Gli effetti che il sensore deve vedere");
	FThermalEnvironment Day;
	Day.AirK = C2K(20.0);
	Day.SunAltitudeDeg = 60.0;
	FThermalInputs Parked;
	Parked.bEngineOn = false;
	const double DarkPaint = Steady(Plate(0.9), Day, Parked), LightPaint = Steady(Plate(0.3), Day, Parked);
	Check(DarkPaint > LightPaint + 5.0 && LightPaint > Day.AirK, "al sole la vernice scura e' piu' calda della chiara, e tutte e due dell'aria",
		Fmt("scura %.1f C, chiara %.1f C, aria 20", K2C(DarkPaint), K2C(LightPaint)));

	FThermalEnvironment Clear;
	Clear.AirK = C2K(10.0);
	Clear.SunAltitudeDeg = -30.0;
	const FThermalModel Car = DefaultThermalModel(1, 1, 4.5);
	const double ColdHull = Steady(Car, Clear, Parked, 0);
	Check(ColdHull < Clear.AirK - 1.0, "di notte con il sereno un mezzo spento e' PIU' FREDDO dell'aria (contrasto invertito)",
		Fmt("scafo %.1f C, aria 10", K2C(ColdHull)));
	FThermalEnvironment Overcast = Clear;
	Overcast.CloudCover = 1.0;
	const double GreyHull = Steady(Car, Overcast, Parked, 0);
	Check(GreyHull > ColdHull + 1.0 && GreyHull < Overcast.AirK + 0.01, "con il coperto quasi all'aria", Fmt("%.1f C", K2C(GreyHull)));

	// Il motore: si accende a mezzogiorno da fermo e freddo.
	FThermalEnvironment Mild;
	Mild.AirK = C2K(15.0);
	Mild.CloudCover = 1.0;
	FThermalState S;
	SoakThermal(Car, Mild, Parked, S);
	const size_t Engine = static_cast<size_t>(Car.FindZone("motore"));
	FThermalInputs Running;
	Running.bEngineOn = true;
	double ReachedAt = -1.0, Peak = 0.0;
	for (int Second = 1; Second <= 1800; ++Second)
	{
		StepThermal(Car, Mild, Running, 1.0, S);
		Peak = std::max(Peak, S.TemperatureK[Engine]);
		if (ReachedAt < 0.0 && S.TemperatureK[Engine] >= C2K(80.0)) { ReachedAt = Second; }
	}
	Check(ReachedAt > 180.0 && ReachedAt < 900.0, "il motore arriva a 80 gradi in qualche minuto", Fmt("%.0f s", ReachedAt));
	Check(Peak <= C2K(90.0) + 1e-6 && S.Constraint[Engine] == 2, "e si ferma a 90 (il termostato)", Fmt("%.2f C", K2C(Peak)));
	const size_t Exhaust = static_cast<size_t>(Car.FindZone("scarico"));
	Check(S.TemperatureK[Exhaust] > C2K(150.0), "lo scarico e' la cosa piu' calda", Fmt("%.0f C", K2C(S.TemperatureK[Exhaust])));
	// Si spegne: in decine di minuti.
	const double Start = S.TemperatureK[Engine];
	double HalfAt = -1.0;
	for (int Second = 1; Second <= 7200; ++Second)
	{
		StepThermal(Car, Mild, Parked, 1.0, S);
		if (HalfAt < 0.0 && S.TemperatureK[Engine] - Mild.AirK <= 0.5 * (Start - Mild.AirK)) { HalfAt = Second; }
	}
	Check(HalfAt > 600.0 && HalfAt < 3600.0, "spento, perde meta' del suo calore in decine di minuti", Fmt("%.0f min", HalfAt / 60.0));

	// Il vento raffredda: lo scafo al sole, fermo, con e senza 10 m/s d'aria.
	FThermalInputs Breezy = Parked;
	Breezy.AirSpeed = 10.0;
	const double Calm = Steady(Car, Day, Parked, 0), Windy = Steady(Car, Day, Breezy, 0);
	Check(Calm - Day.AirK > 2.0 * (Windy - Day.AirK) && Windy > Day.AirK, "il vento porta lo scafo verso l'aria", Fmt("calmo %.1f C, 10 m/s %.1f C", K2C(Calm), K2C(Windy)));

	// Le ruote si scaldano andando.
	FThermalInputs Driving = Running;
	Driving.GroundSpeed = 20.0;
	Driving.AirSpeed = 20.0;
	const size_t Wheels = static_cast<size_t>(Car.FindZone("ruote"));
	Check(Steady(Car, Mild, Driving, Wheels) > Steady(Car, Mild, Running, Wheels) + 3.0, "le ruote si scaldano andando (l'attrito)");

	// Il missile: il pennacchio a 1500 gradi, finche' il motore va.
	const FThermalModel Missile = DefaultThermalModel(2, 2, 3.0);
	FThermalState M;
	SoakThermal(Missile, Mild, Running, M);
	Check(std::fabs(M.TemperatureK[1] - C2K(1500.0)) < 1e-9 && M.Constraint[1] == 1, "il pennacchio di un missile a 1500 gradi");
	StepThermal(Missile, Mild, Parked, 5.0, M);
	Check(M.TemperatureK[1] < C2K(1500.0), "a motore spento si raffredda", Fmt("%.0f C dopo 5 s", K2C(M.TemperatureK[1])));

	// Un'auto che brucia per 10 minuti: la lamiera a centinaia di gradi, e dopo un'ora ancora calda.
	FThermalState Burn;
	SoakThermal(Car, Mild, Parked, Burn);
	FThermalInputs Fire = Parked;
	Fire.FirePowerPerArea = ThermalFireFlux;
	for (int Second = 0; Second < 600; ++Second) { StepThermal(Car, Mild, Fire, 1.0, Burn); }
	const double Burnt = Burn.TemperatureK[0];
	for (int Second = 0; Second < 3600; ++Second) { StepThermal(Car, Mild, Parked, 1.0, Burn); }
	Check(Burnt > C2K(250.0) && Burn.TemperatureK[0] > Mild.AirK + 15.0, "un'auto che brucia 10 minuti: lo scafo a centinaia di gradi, e un'ora dopo ancora caldo",
		Fmt("%.0f C, dopo un'ora %.0f C", K2C(Burnt), K2C(Burn.TemperatureK[0])));

	// La persona: 30 gradi, sempre.
	const FThermalModel Person = DefaultThermalModel(3, 1, 1.8);
	Check(std::fabs(Steady(Person, Clear, Parked) - C2K(30.0)) < 1e-9, "una persona a 30 gradi, anche di notte");

	// La nave: lo scafo tenuto dall'acqua.
	const FThermalModel Ship = DefaultThermalModel(1, 3, 50.0);
	FThermalEnvironment Sea = Clear;
	Sea.WaterK = C2K(14.0);
	const double ShipHull = Steady(Ship, Sea, Parked, 0);
	Check(ShipHull > ColdHull && std::fabs(ShipHull - Sea.WaterK) < std::fabs(ColdHull - Sea.WaterK),
		"lo scafo di una nave, di notte, sta vicino all'acqua (14) piu' di un'auto all'aria", Fmt("%.1f C", K2C(ShipHull)));

	// L'aereo veloce: l'aria si ferma sulla pelle e la scalda.
	const FThermalModel Jet = DefaultThermalModel(1, 2, 15.0);
	FThermalEnvironment High;
	High.AirK = C2K(-40.0);
	FThermalInputs Fast = Running;
	Fast.AirSpeed = 250.0;
	FThermalInputs Slow = Running;
	Slow.AirSpeed = 0.0;
	const double Recovery = RecoveryTemperatureK(High.AirK, 250.0);
	Check(Steady(Jet, High, Fast, 0) > High.AirK + 15.0 && std::fabs(Steady(Jet, High, Fast, 0) - Recovery) < 3.0,
		"un aereo a 250 m/s a -40: la fusoliera va alla temperatura di recupero, ben sopra l'aria",
		Fmt("%.1f C (recupero %.1f C)", K2C(Steady(Jet, High, Fast, 0)), K2C(Recovery)));
	Check(Steady(Jet, High, Slow, 0) > Steady(Jet, High, Fast, 0), "fermo con il motore acceso e' piu' calda: l'aria che passa la tiene la'",
		Fmt("%.1f C", K2C(Steady(Jet, High, Slow, 0))));
}

static void TestDescriptor()
{
	Section("Il descrittore e le parti");
	const std::string Text = R"({
	  "thermal": {
	    "zones": [
	      { "name": "scafo", "capacity": 4e6, "area": 30, "absorptance": 0.75, "top": 0.4, "parts": ["Hull", "torretta"] },
	      { "name": "motore", "capacity": 3e5, "area": 3, "power": 40000, "max_c": 90, "keywords": ["engine"] },
	      { "name": "fari", "capacity": 100, "area": 0.1, "fixed_c": 60, "when": "always" },
	      { "name": "rotta", "capacity": -5, "emissivity": 3, "when": "boh" },
	      { "capacity": 1 }
	    ],
	    "links": [ { "from": "motore", "to": "scafo", "conductance": 80 }, { "from": "motore", "to": "nessuno", "conductance": 1 } ]
	  }
	})";
	Json::FValue Root;
	std::string Error;
	const bool bJson = Json::Parse(Text, Root, Error);
	FThermalModel M;
	const bool bParsed = bJson && ParseThermalSection(Root["thermal"], M);
	Check(bParsed && M.Zones.size() == 4 && M.Links.size() == 1 && M.bFromDescriptor, "la sezione 'thermal' si legge: 4 zone, 1 collegamento",
		Fmt("%.0f zone, %.0f avvisi", static_cast<double>(M.Zones.size()), static_cast<double>(M.Warnings.size())));
	if (!bParsed) { return; }
	Check(std::fabs(M.Zones[0].Capacity - 4.0e6) < 1e-6 && std::fabs(M.Zones[1].MaxK - C2K(90.0)) < 1e-9 && M.Zones[1].When == EThermalWhen::Engine,
		"i numeri (anche 4e6), max_c in kelvin, 'when' di default 'engine' per chi ha potenza");
	Check(M.Zones[2].When == EThermalWhen::Always && std::fabs(M.Zones[2].FixedK - C2K(60.0)) < 1e-9, "fixed_c e when: always");
	Check(M.Warnings.size() == 5 && M.Zones[3].Capacity > 0.0 && M.Zones[3].Emissivity <= 1.0,
		"le voci sbagliate sono avvisi (capacita' negativa, emissivita' 3, when sconosciuto, nome mancante, collegamento a una zona che non c'e')",
		M.Warnings.empty() ? std::string() : M.Warnings[0]);
	Json::FValue Empty;
	FThermalModel None;
	Check(!ParseThermalSection(Empty, None) && None.Zones.empty(), "senza sezione: niente (si usano le zone di serie)");

	// Le zone delle parti: per nome, per parola, dalla madre; la radice nella prima.
	FModelRig Rig;
	const char* Names[] = { "radice", "HULL", "Engine_Block", "fan", "wheel_fl", "torretta", "canna" };
	const int32_t Parents[] = { -1, 0, 1, 2, 1, 1, 5 };
	for (int I = 0; I < 7; ++I)
	{
		FRigPart Part;
		Part.Name = Names[I];
		Part.Parent = Parents[I];
		Rig.Parts.push_back(Part);
	}
	const std::vector<int32_t> Z = PartZones(Rig, M);
	Check(Z[0] == 0 && Z[1] == 0 && Z[2] == 1 && Z[3] == 1 && Z[4] == 0 && Z[5] == 0 && Z[6] == 0,
		"descrittore: 'Hull' per nome (maiuscole a parte), 'Engine_Block' per parola, il ventilatore dalla madre, il resto nello scafo");
	const FThermalModel Car = DefaultThermalModel(1, 1, 4.5);
	const std::vector<int32_t> D = PartZones(Rig, Car);
	Check(D[2] == Car.FindZone("motore") && D[3] == Car.FindZone("motore") && D[4] == Car.FindZone("ruote") && D[5] == 0,
		"di serie: il motore e le ruote si riconoscono dai nomi");

	// I nodi da tenere nel rig.
	FModel Model;
	for (const char* Name : { "root", "hull", "engine_deck", "exhaust_pipe", "Torretta", "WHEEL_RR" })
	{
		FModelNode Node;
		Node.Name = Name;
		Model.Nodes.push_back(Node);
	}
	const std::vector<std::string> Keep = ThermalKeepNodes(Model, &M);
	const auto Has = [&Keep](const char* Name) { for (const std::string& K : Keep) { if (K == Name) { return true; } } return false; };
	Check(Has("engine_deck") && Has("exhaust_pipe") && Has("WHEEL_RR") && Has("Hull") && Has("torretta") && !Has("root"),
		"il rig tiene le parti che le zone nominano o riconoscono (non la radice)");

	// Cambio di modello: le zone con lo stesso nome tengono la temperatura.
	FThermalEnvironment Env;
	FThermalInputs In;
	FThermalState Old;
	SoakThermal(Car, Env, In, Old);
	Old.TemperatureK[static_cast<size_t>(Car.FindZone("motore"))] = C2K(77.0);
	FThermalState New;
	RemapThermal(Car, Old, M, Env, In, New);
	Check(New.TemperatureK.size() == M.Zones.size() && std::fabs(New.TemperatureK[1] - C2K(77.0)) < 1e-9 && std::fabs(New.TemperatureK[2] - C2K(60.0)) < 1e-9,
		"arriva il descrittore: il motore tiene i suoi 77 gradi, i fari nuovi partono a regime");

	// Le zone di serie scalano con la grandezza.
	const FThermalModel Tank = DefaultThermalModel(1, 1, 9.0);
	Check(std::fabs(Tank.Zones[0].Area / Car.Zones[0].Area - 4.0) < 1e-9 && std::fabs(Tank.Zones[0].Capacity / Car.Zones[0].Capacity - 8.0) < 1e-9,
		"un mezzo lungo il doppio: area x4, capacita' x8");
}

static void TestColours()
{
	Section("I falsi colori");
	double Black[3], White[3], Mid[3], Hot[3];
	ThermalColour(C2K(-50.0), C2K(-20.0), C2K(120.0), Black);
	ThermalColour(C2K(500.0), C2K(-20.0), C2K(120.0), White);
	ThermalColour(C2K(50.0), C2K(-20.0), C2K(120.0), Mid);
	ThermalColour(C2K(90.0), C2K(-20.0), C2K(120.0), Hot);
	Check(Black[0] == 0.0 && Black[1] == 0.0 && Black[2] == 0.0 && White[0] == 1.0 && White[1] == 1.0 && White[2] == 1.0,
		"sotto il minimo nero, sopra il massimo bianco");
	double Previous = -1.0;
	bool bBrighter = true;
	for (int Step = 0; Step <= 100; ++Step)
	{
		double C[3];
		ThermalColour(C2K(-20.0 + 1.4 * Step), C2K(-20.0), C2K(120.0), C);
		const double Luma = 0.2126 * C[0] + 0.7152 * C[1] + 0.0722 * C[2];
		bBrighter = bBrighter && Luma >= Previous - 0.03;
		Previous = Luma;
	}
	Check(bBrighter, "piu' caldo, piu' chiaro (quasi sempre: la tavolozza 'ferro')");
	Check(Hot[0] > Mid[0] - 1e-9 && Hot[1] > Mid[1], "90 gradi piu' giallo di 50", Fmt("%.2f %.2f %.2f", Hot[0], Hot[1], Hot[2]));
}

int main()
{
	std::printf("=====================================================\n");
	std::printf(" GeoModels -- la termica (M4)\n");
	std::printf("=====================================================\n");
	TestWorld();
	TestSolver();
	TestEffects();
	TestDescriptor();
	TestColours();
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
