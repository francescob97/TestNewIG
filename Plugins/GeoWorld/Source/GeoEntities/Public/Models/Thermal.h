// =============================================================================
//  Thermal.h -- Quanto e' calda ogni parte di un'entita'. STRATO: C++ PURO.
//
//  Un sensore IR non vede il colore: vede quanto irraggia ogni superficie,
//  cioe' la sua temperatura e la sua emissivita'. Qui si calcola la
//  temperatura, con un modello a NODI CONCENTRATI (docs/modelli-design.md,
//  sezione 9): ogni entita' ha poche ZONE (scafo, motore, scarico, ruote,
//  ugello...), ognuna con una temperatura sola, e per ognuna
//
//      C dT/dt = P                                    potenza interna (motore, attrito)
//              + a A_sole E_sole + a A F_cielo E_diff  il sole, diretto e diffuso
//              + e s A (F_cielo T_cielo^4 + F_suolo T_suolo^4 - T^4)   irraggiamento
//              + h A (T_rec - T)                        convezione (h cresce con l'aria che passa)
//              + h_acqua A_acqua (T_acqua - T)          lo scafo nell'acqua
//              + somma G_ij (T_j - T)                   conduzione fra zone
//
//  Si integra con EULERO IMPLICITO: stabile con qualsiasi passo, anche con
//  zone leggere e passi lunghi; con il passo infinito da' direttamente lo
//  stato stazionario (Soak: un'entita' appena apparsa e' gia' "a regime").
//  Il termine T^4 si linearizza attorno alla stima e si itera (Newton).
//
//  Due vincoli:
//    - una zona FISSA (fixed_c) quando e' attiva sta a quella temperatura: il
//      pennacchio di un missile, l'ugello di un getto, una persona (33 gradi);
//    - un TERMOSTATO (max_c): il motore non supera i 90 gradi, perche' il
//      radiatore porta via il resto. Se la soluzione lo supera, la zona si
//      fissa al massimo e si risolve di nuovo.
//
//  Gli ingressi del mondo: l'aria (temperatura, vento), il sole (altezza),
//  le nuvole (che tolgono il sole diretto e scaldano il cielo), l'acqua; e
//  dell'entita': la velocita' rispetto all'aria e al suolo, il motore.
//
//  Le zone vengono dal descrittore del modello ("thermal") o, senza, dai
//  valori di serie del dominio (DefaultThermalModel), scalati con la
//  grandezza del modello. Ogni parte del rig va in una zona (PartZones).
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "Models/Json.h"
#include "Models/ModelData.h"
#include "Models/ModelRig.h"

namespace GeoWorld::Models
{
	namespace ThermalConstants
	{
		/** Stefan-Boltzmann, W/(m^2 K^4). */
		constexpr double StefanBoltzmann = 5.670374419e-8;
		constexpr double ZeroCelsiusK = 273.15;
		/** La luce del sole fuori dall'atmosfera, W/m^2. */
		constexpr double SolarConstant = 1361.0;
		/** Il calore specifico dell'aria a pressione costante, J/(kg K), e il fattore di recupero (strato limite turbolento). */
		constexpr double AirCp = 1005.0;
		constexpr double RecoveryFactor = 0.85;
		/** La convezione verso l'acqua che scorre lungo uno scafo, W/(m^2 K). */
		constexpr double WaterCoefficient = 500.0;
		constexpr double Pi = 3.14159265358979323846;
	}

	/** Quando una zona e' attiva (la sua potenza, la sua temperatura fissa). */
	enum class EThermalWhen : uint8_t { Always, Engine, Moving };

	struct FThermalZone
	{
		std::string Name;
		/** La capacita' termica, J/K: massa per calore specifico (acciaio 500 J/(kg K)). */
		double Capacity = 1.0e5;
		/** L'area che scambia con l'aria, m^2. */
		double Area = 1.0;
		double Emissivity = 0.9;
		/** L'assorbimento della luce del sole (vernice chiara 0,3, scura 0,9). */
		double Absorptance = 0.6;
		/** La parte dell'area che guarda in alto (il resto guarda di lato): sole dall'alto, cielo. */
		double TopFraction = 0.3;
		/** La potenza interna quando e' attiva, W; e quella in piu' per m/s di velocita' sul suolo (attrito delle ruote). */
		double Power = 0.0;
		double PowerPerSpeed = 0.0;
		EThermalWhen When = EThermalWhen::Engine;
		/** Termostato: non oltre questa temperatura (K; 0 nessuno). */
		double MaxK = 0.0;
		/** Attiva, sta a questa temperatura (K; 0 no). */
		double FixedK = 0.0;
		/** La parte dell'area nell'acqua (una nave: 0,3). */
		double WaterFraction = 0.0;
		/** Le parti del modello che ne fanno parte (per nome), e le parole che nei nomi la riconoscono. */
		std::vector<std::string> Parts;
		std::vector<std::string> Keywords;
	};

	/** Conduzione fra due zone, W/K. */
	struct FThermalLink
	{
		int32_t A = 0, B = 0;
		double Conductance = 0.0;
	};

	struct FThermalModel
	{
		std::vector<FThermalZone> Zones;
		std::vector<FThermalLink> Links;
		/** Da dove viene, per i messaggi ("descrittore", "di serie: veicolo terrestre, 4.5 m"). */
		std::string Origin;
		bool bFromDescriptor = false;
		std::vector<std::string> Warnings;

		int32_t FindZone(const std::string& Name) const
		{
			const std::string Wanted = LowerCaseCopy(Name);
			for (size_t I = 0; I < Zones.size(); ++I) { if (LowerCaseCopy(Zones[I].Name) == Wanted) { return static_cast<int32_t>(I); } }
			return -1;
		}
	};

	/** Il mondo attorno a un'entita'. */
	struct FThermalEnvironment
	{
		double AirK = 288.15;
		double WaterK = 286.15;
		/** L'altezza del sole sull'orizzonte, gradi (sotto zero: notte). */
		double SunAltitudeDeg = -90.0;
		/** Quanto cielo coprono le nuvole, 0..1. */
		double CloudCover = 0.0;
	};

	/** L'entita'. */
	struct FThermalInputs
	{
		/** La velocita' rispetto all'aria (moto meno vento), m/s: la convezione. */
		double AirSpeed = 0.0;
		/** La velocita' sul suolo, m/s: l'attrito delle ruote, le zone "moving". */
		double GroundSpeed = 0.0;
		bool bEngineOn = true;
		/** Il fuoco sulle superfici (il danno, M6), W/m^2: un incendio che lambisce lo scafo ne da' decine di migliaia. */
		double FirePowerPerArea = 0.0;
	};

	/** Le fiamme di un incendio sulle superfici di un mezzo, W/m^2 (una frazione del calore dell'incendio va nella lamiera). */
	constexpr double ThermalFireFlux = 20000.0;

	struct FThermalState
	{
		std::vector<double> TemperatureK;
		/** Per zona: 0 libera, 1 fissa (fixed_c), 2 al termostato (max_c). Dall'ultimo passo. */
		std::vector<uint8_t> Constraint;
	};

	// =========================================================================
	//  Il mondo: sole, cielo, suolo, aria che passa
	// =========================================================================

	struct FSolarFlux
	{
		/** Il sole diretto su una superficie perpendicolare, e il diffuso del cielo su una orizzontale, W/m^2. */
		double DirectNormal = 0.0;
		double DiffuseHorizontal = 0.0;
		double SinAltitude = 0.0;

		/** Su una superficie orizzontale: diretto piu' diffuso. */
		double Global() const { return DirectNormal * std::max(0.0, SinAltitude) + DiffuseHorizontal; }
	};

	/**
	 * Il sole con il cielo sereno: la massa d'aria di Kasten e Young (1989) e
	 * l'attenuazione di Meinel (0,7^(AM^0,678)). Le nuvole tolgono il sole
	 * diretto in proporzione alla copertura e aggiungono diffuso (coperto:
	 * il 28% del sereno, che e' quello che si misura).
	 */
	inline FSolarFlux SolarFlux(double SunAltitudeDeg, double CloudCover)
	{
		using namespace ThermalConstants;
		FSolarFlux Flux;
		if (!(SunAltitudeDeg > 0.0)) { return Flux; }
		const double Altitude = std::min(90.0, SunAltitudeDeg);
		Flux.SinAltitude = std::sin(Altitude * Pi / 180.0);
		const double AirMass = 1.0 / (Flux.SinAltitude + 0.50572 * std::pow(Altitude + 6.07995, -1.6364));
		const double Clear = SolarConstant * std::pow(0.7, std::pow(AirMass, 0.678));
		const double Cover = std::clamp(CloudCover, 0.0, 1.0);
		Flux.DirectNormal = Clear * (1.0 - Cover);
		Flux.DiffuseHorizontal = Clear * Flux.SinAltitude * (0.12 + 0.16 * Cover);
		return Flux;
	}

	/**
	 * La temperatura del cielo (quella di un corpo nero che irraggerebbe come
	 * il cielo, su tutte le lunghezze d'onda): sereno con la formula di
	 * Swinbank (1963), 0,0552 T^1,5 (a 15 gradi d'aria il cielo "e'" a -3);
	 * coperto 2 gradi sotto l'aria. In mezzo, si mescolano le potenze.
	 */
	inline double SkyTemperatureK(double AirK, double CloudCover)
	{
		const double Clear = 0.0552 * std::pow(std::max(AirK, 150.0), 1.5);
		const double Overcast = AirK - 2.0;
		const double Cover = std::clamp(CloudCover, 0.0, 1.0);
		return std::pow((1.0 - Cover) * std::pow(Clear, 4.0) + Cover * std::pow(Overcast, 4.0), 0.25);
	}

	/**
	 * Il suolo attorno: piu' caldo dell'aria con il sole (12 gradi a 1000
	 * W/m^2), piu' freddo di notte con il cielo sereno (3 gradi). E' il fondo
	 * che le parti di lato "vedono"; il fondo vero dei sensori e' un altro
	 * capitolo (le classi di copertura del suolo).
	 */
	inline double GroundTemperatureK(double AirK, const FSolarFlux& Sun, double CloudCover)
	{
		const double Night = Sun.SinAltitude > 0.0 ? 0.0 : 1.0;
		return AirK + 0.012 * Sun.Global() - 3.0 * (1.0 - std::clamp(CloudCover, 0.0, 1.0)) * Night;
	}

	/**
	 * La convezione, W/(m^2 K): 5,7 + 3,8 v fino a 5 m/s (McAdams, la
	 * formula delle lastre al vento), poi come v^0,8 (convezione forzata
	 * turbolenta), continua a 5 m/s.
	 */
	inline double ConvectionCoefficient(double AirSpeed)
	{
		const double V = std::max(0.0, AirSpeed);
		return V <= 5.0 ? 5.7 + 3.8 * V : 24.7 * std::pow(V / 5.0, 0.8);
	}

	/** L'aria che si ferma sulla superficie si scalda: T + r v^2 / (2 cp). Un aereo a 300 m/s: +38 gradi. */
	inline double RecoveryTemperatureK(double AirK, double AirSpeed)
	{
		using namespace ThermalConstants;
		return AirK + RecoveryFactor * AirSpeed * AirSpeed / (2.0 * AirCp);
	}

	inline bool IsThermalZoneActive(const FThermalZone& Zone, const FThermalInputs& In)
	{
		switch (Zone.When)
		{
		case EThermalWhen::Always: return true;
		case EThermalWhen::Engine: return In.bEngineOn;
		default: return std::fabs(In.GroundSpeed) > 0.3;
		}
	}

	// =========================================================================
	//  Il passo
	// =========================================================================

	namespace ThermalDetail
	{
		/** A x = b con l'eliminazione di Gauss e il pivot parziale (poche zone: denso va benissimo). False se singolare. */
		inline bool Solve(std::vector<std::vector<double>> A, std::vector<double> B, std::vector<double>& X)
		{
			const size_t N = B.size();
			for (size_t Column = 0; Column < N; ++Column)
			{
				size_t Pivot = Column;
				for (size_t Row = Column + 1; Row < N; ++Row) { if (std::fabs(A[Row][Column]) > std::fabs(A[Pivot][Column])) { Pivot = Row; } }
				if (std::fabs(A[Pivot][Column]) < 1e-300) { return false; }
				std::swap(A[Pivot], A[Column]);
				std::swap(B[Pivot], B[Column]);
				for (size_t Row = Column + 1; Row < N; ++Row)
				{
					const double Factor = A[Row][Column] / A[Column][Column];
					if (Factor == 0.0) { continue; }
					for (size_t K = Column; K < N; ++K) { A[Row][K] -= Factor * A[Column][K]; }
					B[Row] -= Factor * B[Column];
				}
			}
			X.assign(N, 0.0);
			for (size_t Index = N; Index-- > 0;)
			{
				double Sum = B[Index];
				for (size_t K = Index + 1; K < N; ++K) { Sum -= A[Index][K] * X[K]; }
				X[Index] = Sum / A[Index][Index];
			}
			return true;
		}
	}

	/**
	 * Un passo di Dt secondi (Eulero implicito). Dt <= 0: lo stato
	 * stazionario con le condizioni di adesso. Uno stato vuoto (o di un altro
	 * modello) parte dall'aria.
	 */
	inline void StepThermal(const FThermalModel& Model, const FThermalEnvironment& Env, const FThermalInputs& In, double Dt, FThermalState& State)
	{
		using namespace ThermalConstants;
		const size_t N = Model.Zones.size();
		if (State.TemperatureK.size() != N) { State.TemperatureK.assign(N, Env.AirK); }
		State.Constraint.assign(N, 0);
		if (N == 0) { return; }
		const bool bSteady = !(Dt > 0.0);
		const FSolarFlux Sun = SolarFlux(Env.SunAltitudeDeg, Env.CloudCover);
		const double SkyK = SkyTemperatureK(Env.AirK, Env.CloudCover);
		const double GroundK = GroundTemperatureK(Env.AirK, Sun, Env.CloudCover);
		const double H = ConvectionCoefficient(In.AirSpeed);
		const double RecoveryK = RecoveryTemperatureK(Env.AirK, In.AirSpeed);
		const double SinUp = std::max(0.0, Sun.SinAltitude);
		const double CosAltitude = std::sqrt(std::max(0.0, 1.0 - SinUp * SinUp));

		const std::vector<double> Old = State.TemperatureK;
		std::vector<double> Guess = Old;
		// Le zone fisse (attive) sono vincoli del passo intero.
		std::vector<uint8_t> Fixed(N, 0);
		for (size_t I = 0; I < N; ++I)
		{
			const FThermalZone& Z = Model.Zones[I];
			if (Z.FixedK > 0.0 && IsThermalZoneActive(Z, In)) { Fixed[I] = 1; }
		}

		std::vector<uint8_t> Constraint(N, 0);
		const int Passes = bSteady ? 20 : 4;
		for (int Pass = 0; Pass < Passes; ++Pass)
		{
			Constraint = Fixed;
			std::vector<double> X;
			// I termostati: si risolve, chi supera il massimo si fissa li', e si risolve di nuovo.
			for (size_t Round = 0; Round <= N; ++Round)
			{
				std::vector<std::vector<double>> A(N, std::vector<double>(N, 0.0));
				std::vector<double> B(N, 0.0);
				for (size_t I = 0; I < N; ++I)
				{
					const FThermalZone& Z = Model.Zones[I];
					if (Constraint[I] != 0)
					{
						A[I][I] = 1.0;
						B[I] = Constraint[I] == 1 ? Z.FixedK : Z.MaxK;
						continue;
					}
					const double Water = std::clamp(Z.WaterFraction, 0.0, 1.0);
					const double AirArea = std::max(0.0, Z.Area) * (1.0 - Water);
					const double WaterArea = std::max(0.0, Z.Area) * Water;
					const double Top = std::clamp(Z.TopFraction, 0.0, 1.0);
					const double SkyView = Top + 0.5 * (1.0 - Top);
					const double Radiation = std::clamp(Z.Emissivity, 0.0, 1.0) * StefanBoltzmann * AirArea;
					const double Star = std::max(Guess[I], 50.0);
					const double Star3 = Star * Star * Star;
					double Power = IsThermalZoneActive(Z, In) ? Z.Power : 0.0;
					Power += Z.PowerPerSpeed * std::fabs(In.GroundSpeed);
					Power += std::max(0.0, In.FirePowerPerArea) * AirArea;
					// Il sole: sulle facce in alto con sin(altezza), su quelle di lato (in tutte le direzioni) in media cos(altezza)/pi.
					const double Solar = std::clamp(Z.Absorptance, 0.0, 1.0)
						* (Sun.DirectNormal * AirArea * (Top * SinUp + (1.0 - Top) * CosAltitude / Pi) + Sun.DiffuseHorizontal * AirArea * SkyView);
					const double Inertia = bSteady ? 0.0 : std::max(0.0, Z.Capacity) / Dt;
					A[I][I] += Inertia + 4.0 * Radiation * Star3 + H * AirArea + WaterCoefficient * WaterArea + 1e-9;
					B[I] += Inertia * Old[I] + Power + Solar
						+ Radiation * (SkyView * std::pow(SkyK, 4.0) + (1.0 - SkyView) * std::pow(GroundK, 4.0) + 3.0 * Star3 * Star)
						+ H * AirArea * RecoveryK + WaterCoefficient * WaterArea * Env.WaterK + 1e-9 * Env.AirK;
				}
				for (const FThermalLink& Link : Model.Links)
				{
					if (Link.A < 0 || Link.B < 0 || static_cast<size_t>(Link.A) >= N || static_cast<size_t>(Link.B) >= N || Link.A == Link.B) { continue; }
					const size_t P = static_cast<size_t>(Link.A), Q = static_cast<size_t>(Link.B);
					const double G = std::max(0.0, Link.Conductance);
					if (Constraint[P] == 0) { A[P][P] += G; A[P][Q] -= G; }
					if (Constraint[Q] == 0) { A[Q][Q] += G; A[Q][P] -= G; }
				}
				if (!ThermalDetail::Solve(A, B, X)) { return; }
				bool bCapped = false;
				for (size_t I = 0; I < N; ++I)
				{
					const FThermalZone& Z = Model.Zones[I];
					if (Constraint[I] == 0 && Z.MaxK > 0.0 && X[I] > Z.MaxK) { Constraint[I] = 2; bCapped = true; }
				}
				if (!bCapped) { break; }
			}
			double Change = 0.0;
			for (size_t I = 0; I < N; ++I) { Change = std::max(Change, std::fabs(X[I] - Guess[I])); }
			Guess = X;
			if (Change < 0.001) { break; }
		}
		State.TemperatureK = Guess;
		State.Constraint = Constraint;
	}

	/** Lo stato stazionario: un'entita' appena apparsa, che si suppone "a regime" da tempo. */
	inline void SoakThermal(const FThermalModel& Model, const FThermalEnvironment& Env, const FThermalInputs& In, FThermalState& State)
	{
		State.TemperatureK.clear();
		StepThermal(Model, Env, In, 0.0, State);
	}

	/**
	 * Un altro modello per la stessa entita' (il suo descrittore e' arrivato):
	 * le zone con lo stesso nome tengono la temperatura, le nuove partono a
	 * regime.
	 */
	inline void RemapThermal(const FThermalModel& From, const FThermalState& FromState, const FThermalModel& To,
		const FThermalEnvironment& Env, const FThermalInputs& In, FThermalState& Out)
	{
		FThermalState Soaked;
		SoakThermal(To, Env, In, Soaked);
		Out = Soaked;
		for (size_t I = 0; I < To.Zones.size(); ++I)
		{
			const int32_t Old = From.FindZone(To.Zones[I].Name);
			if (Old >= 0 && static_cast<size_t>(Old) < FromState.TemperatureK.size()) { Out.TemperatureK[I] = FromState.TemperatureK[static_cast<size_t>(Old)]; }
		}
	}

	// =========================================================================
	//  Le zone: di serie, dal descrittore, e le parti
	// =========================================================================

	/** Le parole che riconoscono le zone di serie nei nomi delle parti (il rig tiene quelle parti). */
	inline const std::vector<std::string>& DefaultThermalKeywords()
	{
		static const std::vector<std::string> Words = { "engine", "motore", "exhaust", "scarico", "muffler", "marmitta",
			"wheel", "ruota", "track", "cingol", "nozzle", "ugello", "plume", "pennacchio", "funnel", "fumaiolo", "stack" };
		return Words;
	}

	namespace ThermalDetail
	{
		inline FThermalZone Zone(const char* Name, double Capacity, double Area, double Absorptance, double Top,
			std::vector<std::string> Keywords = {})
		{
			FThermalZone Z;
			Z.Name = Name;
			Z.Capacity = Capacity;
			Z.Area = Area;
			Z.Absorptance = Absorptance;
			Z.TopFraction = Top;
			Z.Keywords = std::move(Keywords);
			return Z;
		}
	}

	/**
	 * Le zone di serie, per tipo di entita' di DIS (Kind: 1 piattaforma, 2
	 * munizione, 3 forma di vita; Domain: 1 terra, 2 aria, 3 superficie, 4
	 * sottomarino). I numeri sono per una grandezza di riferimento (un'auto
	 * di 4,5 m, un aereo di 15, una nave di 50) e scalano con quella del
	 * modello: le aree con il quadrato, le capacita' con il cubo, le
	 * potenze con il quadrato. Sono ordini di grandezza: per un modello che
	 * conta, il descrittore.
	 */
	inline FThermalModel DefaultThermalModel(uint8_t Kind, uint8_t Domain, double ExtentM)
	{
		using ThermalDetail::Zone;
		using namespace ThermalConstants;
		FThermalModel M;
		double Reference = 4.5;
		const auto Link = [&M](const char* A, const char* B, double G) { M.Links.push_back({ M.FindZone(A), M.FindZone(B), G }); };
		const auto Celsius = [](double C) { return C + ZeroCelsiusK; };
		if (Kind == 3)
		{
			// Una persona: la pelle e i vestiti a 30 gradi, sempre (si regola da sola).
			Reference = 1.8;
			M.Origin = "di serie: forma di vita";
			FThermalZone Body = Zone("corpo", 2.0e5, 1.8, 0.6, 0.2);
			Body.FixedK = Celsius(30.0);
			Body.Emissivity = 0.97;
			Body.When = EThermalWhen::Always;
			M.Zones.push_back(Body);
		}
		else if (Kind == 2)
		{
			// Una munizione: il corpo, e il pennacchio del motore a 1500 gradi.
			Reference = 3.0;
			M.Origin = "di serie: munizione";
			M.Zones.push_back(Zone("corpo", 2.0e4, 2.0, 0.5, 0.4));
			FThermalZone Plume = Zone("pennacchio", 1.0e3, 0.5, 0.0, 0.3, { "plume", "pennacchio", "nozzle", "ugello" });
			Plume.FixedK = Celsius(1500.0);
			M.Zones.push_back(Plume);
		}
		else if (Kind == 1 && Domain == 2)
		{
			Reference = 15.0;
			M.Origin = "di serie: aereo";
			M.Zones.push_back(Zone("fusoliera", 2.0e6, 80.0, 0.5, 0.4));
			FThermalZone Engine = Zone("motore", 3.0e5, 6.0, 0.5, 0.3, { "engine", "motore" });
			Engine.Power = 2.0e5;
			Engine.MaxK = Celsius(300.0);
			M.Zones.push_back(Engine);
			FThermalZone Nozzle = Zone("ugello", 2.0e4, 1.5, 0.5, 0.3, { "nozzle", "ugello", "exhaust", "scarico" });
			Nozzle.FixedK = Celsius(500.0);
			M.Zones.push_back(Nozzle);
			Link("motore", "fusoliera", 150.0);
			Link("ugello", "motore", 50.0);
		}
		else if (Kind == 1 && (Domain == 3 || Domain == 4))
		{
			Reference = 50.0;
			const bool bSubmarine = Domain == 4;
			M.Origin = bSubmarine ? "di serie: sottomarino" : "di serie: nave";
			FThermalZone Hull = Zone("scafo", 5.0e7, 900.0, 0.6, 0.3);
			Hull.WaterFraction = bSubmarine ? 0.95 : 0.35;
			M.Zones.push_back(Hull);
			if (!bSubmarine)
			{
				FThermalZone Funnel = Zone("fumaiolo", 2.0e5, 20.0, 0.6, 0.2, { "funnel", "fumaiolo", "stack", "exhaust", "scarico" });
				Funnel.Power = 2.0e5;
				Funnel.MaxK = Celsius(200.0);
				M.Zones.push_back(Funnel);
				Link("fumaiolo", "scafo", 200.0);
			}
		}
		else if (Kind == 1 && Domain == 1)
		{
			M.Origin = "di serie: veicolo terrestre";
			M.Zones.push_back(Zone("scafo", 4.0e5, 14.0, 0.6, 0.35));
			FThermalZone Engine = Zone("motore", 1.5e5, 2.0, 0.6, 0.5, { "engine", "motore" });
			Engine.Power = 2.5e4;
			Engine.MaxK = Celsius(90.0);
			M.Zones.push_back(Engine);
			FThermalZone Exhaust = Zone("scarico", 8.0e3, 0.4, 0.6, 0.2, { "exhaust", "scarico", "muffler", "marmitta" });
			Exhaust.Power = 4.0e3;
			M.Zones.push_back(Exhaust);
			FThermalZone Wheels = Zone("ruote", 4.0e4, 2.5, 0.8, 0.1, { "wheel", "ruota", "track", "cingol" });
			Wheels.PowerPerSpeed = 150.0;
			Wheels.When = EThermalWhen::Moving;
			M.Zones.push_back(Wheels);
			Link("motore", "scafo", 60.0);
			Link("scarico", "scafo", 5.0);
			Link("ruote", "scafo", 4.0);
		}
		else
		{
			M.Origin = "di serie: oggetto";
			M.Zones.push_back(Zone("corpo", 1.0e5, 6.0, 0.6, 0.3));
		}
		// La grandezza del modello.
		const double Scale = ExtentM > 0.1 ? ExtentM / Reference : 1.0;
		for (FThermalZone& Z : M.Zones)
		{
			Z.Area *= Scale * Scale;
			Z.Capacity *= Scale * Scale * Scale;
			Z.Power *= Scale * Scale;
			Z.PowerPerSpeed *= Scale * Scale;
		}
		for (FThermalLink& L : M.Links) { L.Conductance *= Scale * Scale; }
		char Size[48];
		std::snprintf(Size, sizeof(Size), ", %.1f m", ExtentM > 0.1 ? ExtentM : Reference);
		M.Origin += Size;
		return M;
	}

	/**
	 * La sezione "thermal" di un descrittore:
	 *
	 *   "thermal": {
	 *     "zones": [ { "name": "motore", "capacity": 3e5, "area": 3, "emissivity": 0.9, "absorptance": 0.6,
	 *                  "top": 0.5, "power": 40000, "power_per_speed": 0, "when": "engine", "max_c": 90,
	 *                  "fixed_c": 0, "water": 0, "parts": ["engine_deck"], "keywords": ["motore"] } ],
	 *     "links": [ { "from": "motore", "to": "scafo", "conductance": 80 } ]
	 *   }
	 *
	 * False se non c'e' (o non ha zone). Le voci sbagliate sono avvisi.
	 */
	inline bool ParseThermalSection(const Json::FValue& Section, FThermalModel& Out)
	{
		using namespace ThermalConstants;
		Out = FThermalModel{};
		if (!Section.IsObject()) { return false; }
		const Json::FValue& Zones = Section["zones"];
		for (size_t I = 0; I < Zones.Size(); ++I)
		{
			const Json::FValue& J = Zones[I];
			FThermalZone Z;
			Z.Name = J["name"].StringOr("");
			const std::string Where = "thermal.zones[" + std::to_string(I) + "]";
			if (Z.Name.empty()) { Out.Warnings.push_back(Where + ": manca 'name'"); continue; }
			if (Out.FindZone(Z.Name) >= 0) { Out.Warnings.push_back(Where + ": la zona '" + Z.Name + "' c'e' gia'"); continue; }
			Z.Capacity = J["capacity"].NumberOr(Z.Capacity);
			Z.Area = J["area"].NumberOr(Z.Area);
			Z.Emissivity = J["emissivity"].NumberOr(Z.Emissivity);
			Z.Absorptance = J["absorptance"].NumberOr(Z.Absorptance);
			Z.TopFraction = J["top"].NumberOr(Z.TopFraction);
			Z.Power = J["power"].NumberOr(0.0);
			Z.PowerPerSpeed = J["power_per_speed"].NumberOr(0.0);
			Z.WaterFraction = J["water"].NumberOr(0.0);
			if (J["max_c"].IsNumber()) { Z.MaxK = J["max_c"].Number + ZeroCelsiusK; }
			if (J["fixed_c"].IsNumber()) { Z.FixedK = J["fixed_c"].Number + ZeroCelsiusK; }
			const std::string When = J["when"].StringOr(Z.FixedK > 0.0 || Z.Power > 0.0 ? "engine" : "always");
			if (When == "always") { Z.When = EThermalWhen::Always; }
			else if (When == "engine") { Z.When = EThermalWhen::Engine; }
			else if (When == "moving") { Z.When = EThermalWhen::Moving; }
			else { Out.Warnings.push_back(Where + ": 'when' sconosciuto '" + When + "' (always, engine, moving)"); }
			if (!(Z.Capacity > 0.0)) { Out.Warnings.push_back(Where + ": 'capacity' deve essere positiva (J/K)"); Z.Capacity = 1.0e5; }
			if (Z.Area < 0.0) { Out.Warnings.push_back(Where + ": 'area' negativa"); Z.Area = 0.0; }
			if (Z.Emissivity < 0.0 || Z.Emissivity > 1.0) { Out.Warnings.push_back(Where + ": 'emissivity' fra 0 e 1"); Z.Emissivity = std::clamp(Z.Emissivity, 0.0, 1.0); }
			if (Z.Absorptance < 0.0 || Z.Absorptance > 1.0) { Out.Warnings.push_back(Where + ": 'absorptance' fra 0 e 1"); Z.Absorptance = std::clamp(Z.Absorptance, 0.0, 1.0); }
			for (const char* Key : { "parts", "keywords" })
			{
				const Json::FValue& List = J[Key];
				for (size_t K = 0; K < List.Size(); ++K)
				{
					if (!List[K].IsString()) { continue; }
					(std::string(Key) == "parts" ? Z.Parts : Z.Keywords).push_back(List[K].String);
				}
			}
			Out.Zones.push_back(Z);
		}
		const Json::FValue& Links = Section["links"];
		for (size_t I = 0; I < Links.Size(); ++I)
		{
			const Json::FValue& J = Links[I];
			FThermalLink L;
			L.A = Out.FindZone(J["from"].StringOr(""));
			L.B = Out.FindZone(J["to"].StringOr(""));
			L.Conductance = J["conductance"].NumberOr(0.0);
			if (L.A < 0 || L.B < 0) { Out.Warnings.push_back("thermal.links[" + std::to_string(I) + "]: 'from' e 'to' devono essere zone"); continue; }
			Out.Links.push_back(L);
		}
		if (Out.Zones.empty()) { return false; }
		Out.bFromDescriptor = true;
		Out.Origin = "descrittore";
		return true;
	}

	/** I nodi del modello che le zone nominano o riconoscono: il rig li deve tenere (FRigOptions::KeepNodes). */
	inline std::vector<std::string> ThermalKeepNodes(const FModel& Model, const FThermalModel* Thermal)
	{
		std::vector<std::string> Out;
		std::vector<std::string> Words = DefaultThermalKeywords();
		if (Thermal)
		{
			for (const FThermalZone& Z : Thermal->Zones)
			{
				for (const std::string& P : Z.Parts) { Out.push_back(P); }
				for (const std::string& K : Z.Keywords) { Words.push_back(K); }
			}
		}
		for (size_t I = 1; I < Model.Nodes.size(); ++I)
		{
			const std::string Name = LowerCaseCopy(Model.Nodes[I].Name);
			if (Name.empty()) { continue; }
			for (const std::string& W : Words)
			{
				if (!W.empty() && Name.find(LowerCaseCopy(W)) != std::string::npos) { Out.push_back(Model.Nodes[I].Name); break; }
			}
		}
		return Out;
	}

	/**
	 * La zona di ogni parte del rig: quella che la nomina, o che la
	 * riconosce dal nome; se no quella della madre (il ventilatore dentro il
	 * motore); la radice, la prima zona.
	 */
	inline std::vector<int32_t> PartZones(const FModelRig& Rig, const FThermalModel& Thermal)
	{
		std::vector<int32_t> Out(Rig.Parts.size(), Thermal.Zones.empty() ? -1 : 0);
		if (Thermal.Zones.empty()) { return Out; }
		for (size_t I = 0; I < Rig.Parts.size(); ++I)
		{
			const std::string Name = LowerCaseCopy(Rig.Parts[I].Name);
			int32_t Found = -1;
			for (size_t Z = 0; Z < Thermal.Zones.size() && Found < 0; ++Z)
			{
				for (const std::string& P : Thermal.Zones[Z].Parts) { if (LowerCaseCopy(P) == Name) { Found = static_cast<int32_t>(Z); break; } }
			}
			for (size_t Z = 0; Z < Thermal.Zones.size() && Found < 0 && I > 0; ++Z)
			{
				for (const std::string& K : Thermal.Zones[Z].Keywords)
				{
					if (!K.empty() && Name.find(LowerCaseCopy(K)) != std::string::npos) { Found = static_cast<int32_t>(Z); break; }
				}
			}
			const int32_t Parent = Rig.Parts[I].Parent;
			if (Found < 0) { Found = (Parent >= 0 && static_cast<size_t>(Parent) < I) ? Out[static_cast<size_t>(Parent)] : 0; }
			Out[I] = Found;
		}
		return Out;
	}

	/**
	 * I falsi colori: dal freddo al caldo, nero, viola, rosso, arancio,
	 * giallo, bianco (la tavolozza "ferro" delle termocamere). Min e Max in
	 * kelvin; Out in 0..1, sRGB.
	 */
	inline void ThermalColour(double TemperatureK, double MinK, double MaxK, double Out[3])
	{
		static const double Stops[6][3] = { { 0.0, 0.0, 0.0 }, { 0.35, 0.0, 0.55 }, { 0.8, 0.05, 0.25 },
			{ 1.0, 0.45, 0.0 }, { 1.0, 0.85, 0.1 }, { 1.0, 1.0, 1.0 } };
		const double Span = MaxK > MinK ? MaxK - MinK : 1.0;
		const double T = std::clamp((TemperatureK - MinK) / Span, 0.0, 1.0) * 5.0;
		const int Low = std::min(4, static_cast<int>(T));
		const double F = T - Low;
		for (int C = 0; C < 3; ++C) { Out[C] = Stops[Low][C] + (Stops[Low + 1][C] - Stops[Low][C]) * F; }
	}
}
