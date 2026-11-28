// =============================================================================
//  CigiTranslator.h -- Da un messaggio CIGI alle cose del motore, e le risposte.
//  STRATO: C++ PURO.
//
//  Il traduttore ricorda quello che l'host ha detto (CIGI dice le cose UNA
//  volta: un'entita' resta dov'e' finche' l'host non la sposta, un'
//  articolazione resta com'e', il meteo resta quello) e a ogni messaggio
//  produce:
//
//   - gli FEntityUpdate per il registro (la forma canonica di EntityState.h):
//     la posizione sul MARE in ECEF (bAboveSeaLevel: la alza il registro con
//     il geoide), l'assetto rispetto al NED del punto, le entita' agganciate,
//     le articolazioni (z in giu' di CIGI -> z in su nostro), l'aspetto dai
//     comandi di componente;
//   - l'AMBIENTE (l'ora del cielo, l'atmosfera, gli strati del meteo), con un
//     segno quando cambia davvero: gli host lo rimandano a ogni frame;
//   - le VISTE (View Control e View Definition) e i SEGMENTI di collisione;
//   - le DOMANDE da fare al mondo questo frame (HAT/HOT, linee di vista),
//     anche quelle periodiche.
//
//  Le risposte si calcolano qui con un FWorld (quattro funzioni date dallo
//  strato Unreal: il geoide, il terreno, la posa di un'entita', un segmento
//  contro il mondo): niente Unreal, e i test le provano con un mondo finto.
//
//  IL TEMPO: con il timestamp valido (IG Control, unita' di 10 µs, che gira
//  a 2^32: ogni 11,9 ore) e' quello dell'host; se no il tempo nostro.
//
//  IL MOTO fra un messaggio e l'altro: con Rate Control l'IG muove l'entita'
//  da solo (velocita' dalle rate, estrapolata dal registro). Senza, e con
//  l'estrapolazione permessa (IG Control E Entity Control), la velocita' e'
//  la differenza fra le ultime due posizioni; se l'host tace su un'entita'
//  per piu' di StopAfterSeconds, si ferma dov'e' (CIGI: chi non riceve
//  comandi sta fermo). Senza estrapolazione: dove dice l'host, e basta.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "Cigi/CigiPackets.h"
#include "Entities/EntityFrames.h"
#include "Entities/EntityRegistry.h"
#include "Entities/TerrainQuery.h"
#include "Geo/Ellipsoid.h"

namespace GeoWorld::Cigi
{
	using Core::FEcef;
	using Core::FGeodetic;
	using Entities::FEntityKey;
	using Entities::FEntityUpdate;
	using Entities::FQuatD;

	/** Il timestamp di IG Control e Start of Frame: unita' di 10 microsecondi. */
	constexpr double TimestampTick = 1.0e-5;

	/**
	 * I componenti di un'entita' (Component Control, classe 0, istanza = id
	 * dell'entita'). CIGI lascia i numeri all'IG: questi sono i nostri, e la
	 * guida li elenca. Lo stato del componente (byte 7) porta il valore.
	 */
	namespace EntityComponent
	{
		/** 0 nessuno, 1 leggero, 2 medio, 3 distrutto. */
		constexpr uint16_t Damage = 0;
		/** 0 spento, 1 acceso. */
		constexpr uint16_t Engine = 1;
		/** Un bit per luce: 0 navigazione, 1 anticollisione, 2 atterraggio, 3 fari, 4 posteriori, 5 stop. */
		constexpr uint16_t Lights = 2;
		constexpr uint16_t Smoke = 3;
		constexpr uint16_t Flames = 4;
		/** 1: l'entita' si ferma (niente estrapolazione, niente rotori). */
		constexpr uint16_t Frozen = 5;
	}

	/** Le classi di Component Control (byte 6). */
	namespace ComponentClass
	{
		constexpr uint8_t Entity = 0, View = 1, ViewGroup = 2, Sensor = 3, RegionalSeaSurface = 4, RegionalTerrainSurface = 5,
			RegionalLayeredWeather = 6, GlobalSeaSurface = 7, GlobalTerrainSurface = 8, GlobalLayeredWeather = 9, Atmosphere = 10,
			CelestialSphere = 11, Event = 12, System = 13;
	}

	/** Gli strati del meteo (Weather Control, Layer ID). */
	namespace WeatherLayer
	{
		constexpr uint8_t GroundFog = 0, Cloud1 = 1, Cloud2 = 2, Cloud3 = 3, Rain = 4, Snow = 5, Sleet = 6, Hail = 7, Sand = 8, Dust = 9;
		constexpr int Count = 10;
	}

	/** La data di Celestial Sphere: MMDDYYYY (12312024 = 31 dicembre 2024). False se non e' una data. */
	inline bool DecodeDate(uint32_t Date, int& OutYear, int& OutMonth, int& OutDay)
	{
		OutMonth = static_cast<int>(Date / 1000000u);
		OutDay = static_cast<int>((Date / 10000u) % 100u);
		OutYear = static_cast<int>(Date % 10000u);
		return OutMonth >= 1 && OutMonth <= 12 && OutDay >= 1 && OutDay <= 31;
	}

	inline uint32_t EncodeDate(int Year, int Month, int Day)
	{
		return static_cast<uint32_t>(Month) * 1000000u + static_cast<uint32_t>(Day) * 10000u + static_cast<uint32_t>(Year);
	}

	/** Quanta pioggia (mm/h) per la gravita' di CIGI (Severity 0..5): debole, moderata, forte, molto forte, violenta, estrema. */
	inline double PrecipitationRateForSeverity(uint8_t Severity)
	{
		static const double Rates[6] = { 1.0, 2.5, 5.0, 10.0, 25.0, 50.0 };
		return Rates[std::min<uint8_t>(Severity, 5)];
	}

	// =========================================================================
	//  L'ambiente
	// =========================================================================

	struct FSkyTime
	{
		bool bValid = false;
		bool bDateValid = false;
		int Year = 2000, Month = 1, Day = 1;
		/** Ore (con i minuti: 14,5 = 14:30). UTC per la ICD 3.3; chi la applica puo' leggerla come locale (geo.Cigi.LocalTime). */
		double Hour = 12.0;
		bool bSun = true, bMoon = true, bStars = true;
		/** 0..1. */
		double StarIntensity = 1.0;

		auto Tie() const { return std::tie(bValid, bDateValid, Year, Month, Day, Hour, bSun, bMoon, bStars, StarIntensity); }
		bool operator==(const FSkyTime& O) const { return Tie() == O.Tie(); }
		bool operator!=(const FSkyTime& O) const { return !(*this == O); }
	};

	struct FAtmosphereState
	{
		bool bValid = false;
		double VisibilityM = 50000.0;
		double TemperatureC = 15.0;
		double HumidityPercent = 50.0;
		/** La direzione DA CUI soffia, gradi dal nord. */
		double WindSpeedMs = 0.0, WindFromDeg = 0.0, VerticalWindMs = 0.0;
		double PressureHpa = 1013.25;

		auto Tie() const { return std::tie(bValid, VisibilityM, TemperatureC, HumidityPercent, WindSpeedMs, WindFromDeg, VerticalWindMs, PressureHpa); }
		bool operator==(const FAtmosphereState& O) const { return Tie() == O.Tie(); }
		bool operator!=(const FAtmosphereState& O) const { return !(*this == O); }
	};

	/** Il meteo riassunto da tutti gli strati globali accesi. */
	struct FWeatherState
	{
		bool bValid = false;
		/** Le nuvole: lo strato acceso (1..3) che copre di piu'. */
		bool bClouds = false;
		double CloudCover = 0.0, CloudBaseM = 0.0, CloudThicknessM = 0.0;
		/** La precipitazione: lo strato acceso (4..7) piu' forte; 0 nessuna. */
		uint8_t PrecipitationLayer = 0;
		double PrecipitationRateMmH = 0.0, PrecipitationCoverage = 0.0;
		/** La nebbia al suolo (strato 0): visibilita' e dove finisce (m sul mare). */
		bool bGroundFog = false;
		double FogVisibilityM = 0.0, FogTopM = 0.0;
		/** I fulmini a caso (un bit di uno strato acceso). */
		bool bLightning = false;

		auto Tie() const
		{
			return std::tie(bValid, bClouds, CloudCover, CloudBaseM, CloudThicknessM, PrecipitationLayer, PrecipitationRateMmH, PrecipitationCoverage,
				bGroundFog, FogVisibilityM, FogTopM, bLightning);
		}
		bool operator==(const FWeatherState& O) const { return Tie() == O.Tie(); }
		bool operator!=(const FWeatherState& O) const { return !(*this == O); }
	};

	/** Gli strati globali (Scope 0) -> il meteo riassunto. */
	inline FWeatherState SummarizeWeather(const FWeatherControl (&Layers)[WeatherLayer::Count], const bool (&bKnown)[WeatherLayer::Count])
	{
		FWeatherState Summary;
		int BestCloud = -1, BestRain = -1;
		for (int L = 0; L < WeatherLayer::Count; ++L)
		{
			if (!bKnown[L]) { continue; }
			Summary.bValid = true;
			const FWeatherControl& C = Layers[L];
			if (!C.bEnabled) { continue; }
			if (C.bRandomLightning && L >= WeatherLayer::Cloud1 && L <= WeatherLayer::Hail) { Summary.bLightning = true; }
			if (L == WeatherLayer::GroundFog)
			{
				Summary.bGroundFog = true;
				Summary.FogVisibilityM = C.Visibility;
				Summary.FogTopM = C.Base + C.Thickness;
			}
			else if (L <= WeatherLayer::Cloud3)
			{
				if (BestCloud < 0 || C.Coverage > Layers[BestCloud].Coverage || (C.Coverage == Layers[BestCloud].Coverage && C.Base < Layers[BestCloud].Base))
				{
					BestCloud = L;
				}
			}
			else if (L <= WeatherLayer::Hail)
			{
				if (BestRain < 0 || C.Severity > Layers[BestRain].Severity
					|| (C.Severity == Layers[BestRain].Severity && C.Coverage > Layers[BestRain].Coverage))
				{
					BestRain = L;
				}
			}
		}
		if (BestCloud >= 0)
		{
			const FWeatherControl& C = Layers[BestCloud];
			Summary.bClouds = C.Coverage > 0.0f;
			Summary.CloudCover = std::clamp(static_cast<double>(C.Coverage) * 0.01, 0.0, 1.0);
			Summary.CloudBaseM = C.Base;
			Summary.CloudThicknessM = std::max(0.0, static_cast<double>(C.Thickness));
		}
		if (BestRain >= 0)
		{
			const FWeatherControl& C = Layers[BestRain];
			Summary.PrecipitationLayer = static_cast<uint8_t>(BestRain);
			Summary.PrecipitationRateMmH = PrecipitationRateForSeverity(C.Severity);
			// Una copertura zero con lo strato acceso: l'host non l'ha detta. Dappertutto.
			Summary.PrecipitationCoverage = C.Coverage > 0.0f ? std::clamp(static_cast<double>(C.Coverage) * 0.01, 0.0, 1.0) : 1.0;
		}
		return Summary;
	}

	// =========================================================================
	//  Le viste
	// =========================================================================

	struct FView
	{
		uint16_t View = 0;
		uint8_t Group = 0;
		/** L'entita' a cui e' attaccata (CIGI: la 0, l'ownship, se l'host non dice altro). */
		uint16_t Entity = 0;
		/** Negli assi dell'entita': metri (avanti, destra, giu') e gradi. */
		double Offset[3] = { 0.0, 0.0, 0.0 };
		double Roll = 0.0, Pitch = 0.0, Yaw = 0.0;
		/** Il campo visivo (gradi, sinistra e basso negativi) e i piani (m): validi se bDefined. */
		bool bDefined = false;
		double Near = 0.1, Far = 100000.0, Left = -30.0, Right = 30.0, Top = 20.0, Bottom = -20.0;
		uint8_t Mirror = 0, Projection = 0, ViewType = 0;

		/** Il campo orizzontale, gradi. */
		double HorizontalFov() const { return Right - Left; }
		double VerticalFov() const { return Top - Bottom; }
	};

	inline void ApplyViewControl(FView& V, const FViewControl& C)
	{
		V.Entity = C.Entity;
		if (C.bX) { V.Offset[0] = C.X; }
		if (C.bY) { V.Offset[1] = C.Y; }
		if (C.bZ) { V.Offset[2] = C.Z; }
		if (C.bRoll) { V.Roll = C.Roll; }
		if (C.bPitch) { V.Pitch = C.Pitch; }
		if (C.bYaw) { V.Yaw = C.Yaw; }
	}

	inline void ApplyViewDefinition(FView& V, const FViewDefinition& D)
	{
		V.Group = D.Group;
		V.bDefined = true;
		if (D.bNear) { V.Near = D.Near; }
		if (D.bFar) { V.Far = D.Far; }
		if (D.bLeft) { V.Left = D.Left; }
		if (D.bRight) { V.Right = D.Right; }
		if (D.bTop) { V.Top = D.Top; }
		if (D.bBottom) { V.Bottom = D.Bottom; }
		V.Mirror = D.Mirror;
		V.Projection = D.Projection;
		V.ViewType = D.ViewType;
	}

	// =========================================================================
	//  Il traduttore
	// =========================================================================

	class FTranslator
	{
	public:
		struct FSettings
		{
			/** Il numero della sorgente nel registro (FEntityKey::Source). */
			uint32_t SourceId = 0;
			/** Ogni quanto ricordare al registro che un'entita' c'e' ancora (CIGI non la ripete). */
			double KeepAliveSeconds = 1.0;
			/** Dopo quanto silenzio un'entita' mossa per differenze si ferma. */
			double StopAfterSeconds = 0.1;
		};

		struct FOutput
		{
			bool bHasIgControl = false;
			FIgControl IgControl;
			/** I secondi di simulazione di questo messaggio. */
			double SimSeconds = 0.0;
			std::vector<FEntityUpdate> Updates;
			/** L'host e' entrato in standby: tutte le entita' tolte. */
			bool bReset = false;
			bool bSkyTimeChanged = false, bAtmosphereChanged = false, bWeatherChanged = false;
			bool bViewsChanged = false;
			bool bSegmentsChanged = false;
			std::vector<FHatHotRequest> HatHot;
			std::vector<FLosSegmentRequest> LosSegments;
			std::vector<FLosVectorRequest> LosVectors;
			/** Cose che non sappiamo fare, dette una volta sola. */
			std::vector<std::string> Notes;
		};

		struct FStats
		{
			uint64_t Messages = 0;
			uint64_t EntityPackets = 0;
			uint64_t Unknown = 0;
			uint64_t Ignored = 0;
		};

		FTranslator() = default;
		explicit FTranslator(const FSettings& InSettings) : Settings(InSettings) {}

		FSettings& GetSettings() { return Settings; }
		const FSettings& GetSettings() const { return Settings; }

		FEntityKey KeyOf(uint16_t Entity) const { return FEntityKey{ Settings.SourceId, Entity }; }

		const FSkyTime& SkyTime() const { return Sky; }
		const FAtmosphereState& Atmosphere() const { return Air; }
		const FWeatherState& Weather() const { return WeatherNow; }
		const std::map<uint16_t, FView>& Views() const { return ViewMap; }
		/** Chiave: entita' * 256 + segmento. */
		const std::map<uint32_t, FCollisionSegment>& Segments() const { return SegmentMap; }
		const FStats& Stats() const { return Counters; }
		uint32_t LastHostFrame() const { return HostFrame; }
		uint8_t Mode() const { return CurrentMode; }
		int8_t Database() const { return CurrentDatabase; }
		size_t ActiveEntities() const
		{
			size_t N = 0;
			for (const auto& Pair : Cache) { N += Pair.second.bActive ? 1 : 0; }
			return N;
		}

		/** Dimentica tutto (una nuova sessione con l'host). */
		void Reset()
		{
			const FSettings Kept = Settings;
			*this = FTranslator(Kept);
		}

		/** Traduce un messaggio. NowSeconds: il tempo nostro (monotòno). */
		void Process(const FMessage& M, double NowSeconds, FOutput& Out)
		{
			Out = FOutput{};
			++Counters.Messages;
			Counters.Unknown += M.Unknown;
			Pending.clear();
			Now = NowSeconds;

			if (!M.bHasIgControl)
			{
				Note(Out, "un messaggio senza IG Control: scartato (CIGI lo vuole per primo)");
				++Counters.Ignored;
				return;
			}
			Out.bHasIgControl = true;
			Out.IgControl = M.IgControl;
			HostFrame = M.IgControl.HostFrame;
			CurrentDatabase = M.IgControl.Database;
			bGlobalExtrapolation = M.IgControl.bExtrapolation;
			Sim = M.IgControl.bTimestampValid ? UnwrapTimestamp(M.IgControl.Timestamp) : NowSeconds;
			Out.SimSeconds = Sim;

			// Standby (0) e offline (3): l'IG ignora tutto il resto; entrarci toglie le entita'.
			const bool bStandby = M.IgControl.Mode == 0 || M.IgControl.Mode == 3;
			const bool bWasStandby = CurrentMode == 0 || CurrentMode == 3;
			const bool bFirst = !bSeenIgControl;
			bSeenIgControl = true;
			CurrentMode = M.IgControl.Mode;
			if (bStandby)
			{
				if (!bWasStandby || bFirst) { ResetEntities(Out); }
				return;
			}

			for (auto& Pair : Cache) { Pair.second.bUpdatedNow = false; Pair.second.bRatesChanged = false; }

			// Le rate prima delle posizioni: la velocita' di chi arriva in questo messaggio le usa gia'.
			for (const FRateControl& Rc : M.Rates) { ApplyRate(Rc, Out); }
			for (const FEntityControl& E : M.Entities) { ApplyEntity(E, Out); }
			for (const FConformalClamped& C : M.Conformal) { ApplyConformal(C, Out); }
			EmitRateChanges();
			IntegratePartRates();
			for (const FArticulatedPart& P : M.Parts) { ApplyPart(P, Out); }
			for (const FShortArticulatedPart& P : M.ShortParts) { ApplyShortPart(P); }
			for (const FComponentControl& C : M.Components) { ApplyComponent(C, Out); }

			ApplyEnvironment(M, Out);
			for (const FViewDefinition& D : M.ViewDefinitions)
			{
				ApplyViewDefinition(ViewFor(D.View), D);
				Out.bViewsChanged = true;
			}
			for (const FViewControl& C : M.Views)
			{
				if (C.Group != 0)
				{
					for (auto& Pair : ViewMap) { if (Pair.second.Group == C.Group) { ApplyViewControl(Pair.second, C); } }
				}
				else
				{
					ApplyViewControl(ViewFor(C.View), C);
				}
				Out.bViewsChanged = true;
			}
			for (const FCollisionSegment& S : M.Segments)
			{
				const uint32_t Key = static_cast<uint32_t>(S.Entity) * 256u + S.Segment;
				if (S.bEnabled) { SegmentMap[Key] = S; }
				else { SegmentMap.erase(Key); }
				Out.bSegmentsChanged = true;
				if (S.bEnabled && S.Mask != 0) { Note(Out, "segmenti di collisione: la maschera dei materiali e' ignorata (nessun materiale)"); }
			}
			QueueRequests(M, Out);
			StopQuietMovers();
			KeepAlive();
			Flush(Out);
		}

	private:
		struct FPartState
		{
			double Value[Models::MotionCount] = {};
			double Rate[Models::MotionCount] = {};
			bool bHas[Models::MotionCount] = {};
			double Time = 0.0;
			bool bChanged = false;
		};

		struct FEntityCache
		{
			bool bActive = false;
			FEntityControl Control;
			bool bHasPose = false;
			Entities::FEntityState State;
			bool bAttached = false;
			bool bMovingByDifference = false;
			bool bUpdatedNow = false;
			double LastEmittedSeconds = -1.0e18;
			bool bRates = false, bRatesLocal = false, bRatesChanged = false;
			double LinearRate[3] = { 0, 0, 0 };
			/** Gradi al secondo: rollio, beccheggio, imbardata. */
			double AngularRate[3] = { 0, 0, 0 };
			/** Le luci "non dette" finche' non arriva il loro componente: le accende la notte. */
			Entities::FEntityAppearance Appearance = InitialAppearance();
			bool bAppearanceSet = false;
			std::map<uint8_t, FPartState> Parts;
		};

		static Entities::FEntityAppearance InitialAppearance()
		{
			Entities::FEntityAppearance A;
			A.bLightsKnown = false;
			return A;
		}

		struct FPeriodic
		{
			int Kind = 0;   // 0 HAT/HOT, 1 segmento, 2 vettore
			FHatHotRequest HatHotRequest;
			FLosSegmentRequest SegmentRequest;
			FLosVectorRequest VectorRequest;
			uint8_t Period = 0;
			uint8_t Countdown = 0;
		};

		// --- Il tempo ---------------------------------------------------------

		double UnwrapTimestamp(uint32_t Stamp)
		{
			if (bHaveStamp && Stamp < LastStamp && LastStamp - Stamp > 0x80000000u) { ++StampWraps; }
			bHaveStamp = true;
			LastStamp = Stamp;
			return (static_cast<double>(StampWraps) * 4294967296.0 + static_cast<double>(Stamp)) * TimestampTick;
		}

		// --- Gli aggiornamenti --------------------------------------------------

		FEntityUpdate& PendingFor(uint16_t Id)
		{
			auto It = Pending.find(Id);
			if (It == Pending.end())
			{
				FEntityUpdate U;
				U.Key = KeyOf(Id);
				U.bHasState = false;
				U.ReceivedSeconds = Now;
				It = Pending.emplace(Id, U).first;
			}
			return It->second;
		}

		/** Mette nell'aggiornamento lo stato della cache (quello che il registro sovrascrive a ogni stato). */
		void FillState(FEntityUpdate& U, uint16_t Id, const FEntityCache& C, Entities::EDeadReckoning Algorithm)
		{
			U.bHasState = true;
			U.State = C.State;
			U.Algorithm = Algorithm;
			U.ModelId = C.Control.Type;
			U.Label = "CIGI " + std::to_string(Id);
			U.bClampToGround = !C.bAttached && C.Control.Clamp != 0;
			U.bAboveSeaLevel = !C.bAttached;
			U.bHasAttach = true;
			U.Attach = Entities::FAttachment{};
			if (C.bAttached)
			{
				U.Attach.bAttached = true;
				U.Attach.Parent = KeyOf(C.Control.Parent);
				U.Attach.Offset = FEcef{ C.Control.Lat, C.Control.Lon, C.Control.Alt };
				U.Attach.Relative = Entities::FEuler{ C.Control.Yaw * Core::DegToRad, C.Control.Pitch * Core::DegToRad, C.Control.Roll * Core::DegToRad };
			}
		}

		/** Le rate dell'entita' -> velocita' in ECEF e velocita' angolari del corpo (rad/s). */
		static void RatesToState(const FEntityCache& C, Entities::FEntityState& S)
		{
			const FGeodetic G = Core::EcefToGeodetic(S.Position, Core::WGS84);
			const FEcef Linear{ C.LinearRate[0], C.LinearRate[1], C.LinearRate[2] };
			const double RollRate = C.AngularRate[0] * Core::DegToRad, PitchRate = C.AngularRate[1] * Core::DegToRad, YawRate = C.AngularRate[2] * Core::DegToRad;
			if (C.bRatesLocal)
			{
				S.Velocity = S.Orientation.Rotate(Linear);
				S.AngularVelocity = FEcef{ RollRate, PitchRate, YawRate };
			}
			else
			{
				S.Velocity = Entities::NedToEcef(G.LatRad, G.LonRad, Linear);
				// Le derivate degli angoli di Eulero -> le velocita' angolari del corpo (p, q, r).
				const Entities::FEuler A = Entities::LocalEulerFromOrientation(G.LatRad, G.LonRad, S.Orientation);
				const double SinRoll = std::sin(A.Roll), CosRoll = std::cos(A.Roll), SinPitch = std::sin(A.Pitch), CosPitch = std::cos(A.Pitch);
				S.AngularVelocity = FEcef{ RollRate - YawRate * SinPitch,
				                           PitchRate * CosRoll + YawRate * SinRoll * CosPitch,
				                           -PitchRate * SinRoll + YawRate * CosRoll * CosPitch };
			}
			S.Acceleration = FEcef{};
			S.AngularAcceleration = FEcef{};
		}

		static Entities::EDeadReckoning AlgorithmFor(const Entities::FEntityState& S)
		{
			const bool bTurns = S.AngularVelocity.Length() > 1.0e-9;
			const bool bMoves = S.Velocity.Length() > 1.0e-9;
			if (bTurns) { return Entities::EDeadReckoning::RPW; }
			return bMoves ? Entities::EDeadReckoning::FPW : Entities::EDeadReckoning::Static;
		}

		void Remove(uint16_t Id, FOutput& Out, bool bWithChildren, int Depth = 0)
		{
			Pending.erase(Id);
			FEntityUpdate U;
			U.Key = KeyOf(Id);
			U.bRemove = true;
			U.ReceivedSeconds = Now;
			Out.Updates.push_back(U);
			// CIGI: chi e' agganciato a un'entita' distrutta se ne va con lei.
			if (!bWithChildren || Depth > 8) { return; }
			std::vector<uint16_t> Children;
			for (const auto& Pair : Cache)
			{
				if (Pair.first != Id && Pair.second.bAttached && Pair.second.Control.Parent == Id) { Children.push_back(Pair.first); }
			}
			for (uint16_t Child : Children)
			{
				Cache.erase(Child);
				Remove(Child, Out, true, Depth + 1);
			}
		}

		void ResetEntities(FOutput& Out)
		{
			for (const auto& Pair : Cache)
			{
				if (!Pair.second.bActive) { continue; }
				FEntityUpdate U;
				U.Key = KeyOf(Pair.first);
				U.bRemove = true;
				U.ReceivedSeconds = Now;
				Out.Updates.push_back(U);
			}
			Cache.clear();
			Periodic.clear();
			SegmentMap.clear();
			Out.bReset = true;
			Out.bSegmentsChanged = true;
		}

		void ApplyEntity(const FEntityControl& E, FOutput& Out)
		{
			++Counters.EntityPackets;
			if (E.State == 2)
			{
				if (Cache.erase(E.Entity) > 0) { Remove(E.Entity, Out, true); }
				return;
			}
			FEntityCache& C = Cache[E.Entity];
			if (E.State == 0)
			{
				// Inattiva: non si disegna, ma l'host la ricorda (e la riaccende con un altro Entity Control).
				if (C.bActive) { Remove(E.Entity, Out, false); }
				C.bActive = false;
				C.Control = E;
				C.bHasPose = false;
				return;
			}
			if (E.Alpha < 255) { Note(Out, "la trasparenza delle entita' (alpha) e' ignorata"); }
			const bool bWasActive = C.bActive;
			const Entities::FEntityState Previous = C.State;
			const bool bHadPose = C.bHasPose && !C.bAttached;
			C.bActive = true;
			C.Control = E;
			C.bAttached = E.bAttached && E.Parent != E.Entity;
			C.bUpdatedNow = true;
			Entities::FEntityState S;
			S.Time = Sim;
			if (C.bAttached)
			{
				// La posa la fa il registro dalla madre; lo stato serve solo se la madre manca.
				const auto Parent = Cache.find(E.Parent);
				if (Parent != Cache.end() && Parent->second.bHasPose) { S.Position = Parent->second.State.Position; S.Orientation = Parent->second.State.Orientation; }
				if (C.bRates) { Note(Out, "Rate Control su un'entita' agganciata: ignorato (si muove con la madre)"); }
				C.State = S;
				C.bHasPose = true;
				C.bMovingByDifference = false;
				FillState(PendingFor(E.Entity), E.Entity, C, Entities::EDeadReckoning::Static);
				return;
			}
			const FGeodetic G = FGeodetic::FromDegrees(E.Lat, E.Lon, E.Alt);
			S.Position = Core::GeodeticToEcef(G, Core::WGS84);
			S.Orientation = Entities::OrientationFromLocalEuler(G.LatRad, G.LonRad,
				Entities::FEuler{ E.Yaw * Core::DegToRad, E.Pitch * Core::DegToRad, E.Roll * Core::DegToRad });
			Entities::EDeadReckoning Algorithm = Entities::EDeadReckoning::Static;
			C.bMovingByDifference = false;
			if (C.bRates)
			{
				RatesToState(C, S);
				Algorithm = AlgorithmFor(S);
			}
			else if (bGlobalExtrapolation && E.bExtrapolation && bWasActive && bHadPose)
			{
				const double Dt = Sim - Previous.Time;
				if (Dt > 1.0e-3 && Dt <= 0.5)
				{
					S.Velocity = (S.Position - Previous.Position) * (1.0 / Dt);
					if (S.Velocity.Length() > 1.0e-6)
					{
						Algorithm = Entities::EDeadReckoning::FPW;
						C.bMovingByDifference = true;
					}
				}
			}
			C.State = S;
			C.bHasPose = true;
			FillState(PendingFor(E.Entity), E.Entity, C, Algorithm);
		}

		void ApplyConformal(const FConformalClamped& Cc, FOutput& Out)
		{
			auto It = Cache.find(Cc.Entity);
			if (It == Cache.end() || !It->second.bActive || It->second.bAttached)
			{
				Note(Out, "Conformal Clamped Entity per un'entita' che non c'e' (o agganciata): ignorato");
				return;
			}
			FEntityCache& C = It->second;
			C.Control.Lat = Cc.Lat;
			C.Control.Lon = Cc.Lon;
			C.Control.Alt = 0.0;
			C.Control.Yaw = Cc.Yaw;
			C.Control.Pitch = 0.0f;
			C.Control.Roll = 0.0f;
			C.Control.Clamp = 2;
			const FGeodetic G = FGeodetic::FromDegrees(Cc.Lat, Cc.Lon, 0.0);
			C.State = Entities::FEntityState{};
			C.State.Time = Sim;
			C.State.Position = Core::GeodeticToEcef(G, Core::WGS84);
			C.State.Orientation = Entities::OrientationFromLocalEuler(G.LatRad, G.LonRad, Entities::FEuler{ Cc.Yaw * Core::DegToRad, 0.0, 0.0 });
			C.bHasPose = true;
			C.bUpdatedNow = true;
			C.bMovingByDifference = false;
			FillState(PendingFor(Cc.Entity), Cc.Entity, C, Entities::EDeadReckoning::Static);
		}

		void ApplyRate(const FRateControl& Rc, FOutput& Out)
		{
			FEntityCache& C = Cache[Rc.Entity];
			if (Rc.bPart)
			{
				FPartState& P = C.Parts[Rc.Part];
				AdvancePart(P);
				// Gli assi di CIGI (z in giu') nella convenzione nostra (z in su).
				P.Rate[static_cast<int>(Models::EMotion::X)] = Rc.XRate;
				P.Rate[static_cast<int>(Models::EMotion::Y)] = Rc.YRate;
				P.Rate[static_cast<int>(Models::EMotion::Z)] = -Rc.ZRate;
				P.Rate[static_cast<int>(Models::EMotion::Roll)] = Rc.RollRate;
				P.Rate[static_cast<int>(Models::EMotion::Pitch)] = Rc.PitchRate;
				P.Rate[static_cast<int>(Models::EMotion::Yaw)] = Rc.YawRate;
				for (int I = 0; I < Models::MotionCount; ++I) { if (P.Rate[I] != 0.0) { P.bHas[I] = true; } }
				P.bChanged = true;
				if (Rc.bLocal) { Note(Out, "Rate Control di una parte negli assi locali: trattato come quelli della madre"); }
				return;
			}
			C.LinearRate[0] = Rc.XRate; C.LinearRate[1] = Rc.YRate; C.LinearRate[2] = Rc.ZRate;
			C.AngularRate[0] = Rc.RollRate; C.AngularRate[1] = Rc.PitchRate; C.AngularRate[2] = Rc.YawRate;
			C.bRatesLocal = Rc.bLocal;
			C.bRates = false;
			for (double V : C.LinearRate) { C.bRates = C.bRates || V != 0.0; }
			for (double V : C.AngularRate) { C.bRates = C.bRates || V != 0.0; }
			C.bRatesChanged = true;
		}

		/** Dove e' arrivata un'entita' che si muove con le sue rate (in linea retta: basta fra due messaggi). */
		void AdvanceByRates(FEntityCache& C) const
		{
			const double Dt = Sim - C.State.Time;
			if (Dt <= 0.0) { return; }
			C.State.Position = C.State.Position + C.State.Velocity * Dt;
			C.State.Orientation = Entities::RotateByBodyRates(C.State.Orientation, C.State.AngularVelocity, Dt);
			C.State.Time = Sim;
		}

		/** Le rate cambiate per chi non ha avuto un Entity Control in questo messaggio. */
		void EmitRateChanges()
		{
			for (auto& Pair : Cache)
			{
				FEntityCache& C = Pair.second;
				if (!C.bRatesChanged || C.bUpdatedNow || !C.bActive || !C.bHasPose || C.bAttached) { continue; }
				AdvanceByRates(C);
				C.State.Time = Sim;
				C.State.Velocity = FEcef{};
				C.State.AngularVelocity = FEcef{};
				if (C.bRates) { RatesToState(C, C.State); }
				C.bMovingByDifference = false;
				FillState(PendingFor(Pair.first), Pair.first, C, AlgorithmFor(C.State));
			}
		}

		/** Una parte con le rate: il valore va avanti fino ad adesso. */
		void AdvancePart(FPartState& P) const
		{
			const double Dt = Sim - P.Time;
			if (Dt > 0.0 && Dt < 60.0)
			{
				for (int I = 0; I < Models::MotionCount; ++I)
				{
					if (P.Rate[I] != 0.0) { P.Value[I] += P.Rate[I] * Dt; P.bChanged = true; }
				}
			}
			P.Time = Sim;
		}

		void IntegratePartRates()
		{
			for (auto& Pair : Cache)
			{
				for (auto& Part : Pair.second.Parts) { AdvancePart(Part.second); }
			}
		}

		static bool MotionFromDof(uint8_t Dof, Models::EMotion& Out)
		{
			switch (Dof)
			{
			case 1: Out = Models::EMotion::X; return true;
			case 2: Out = Models::EMotion::Y; return true;
			case 3: Out = Models::EMotion::Z; return true;
			case 4: Out = Models::EMotion::Yaw; return true;
			case 5: Out = Models::EMotion::Pitch; return true;
			case 6: Out = Models::EMotion::Roll; return true;
			default: return false;
			}
		}

		static void SetAxis(FPartState& P, Models::EMotion Motion, double CigiValue)
		{
			const int I = static_cast<int>(Motion);
			P.Value[I] = Motion == Models::EMotion::Z ? -CigiValue : CigiValue;
			P.bHas[I] = true;
			P.bChanged = true;
		}

		void ApplyPart(const FArticulatedPart& A, FOutput& Out)
		{
			FPartState& P = Cache[A.Entity].Parts[A.Part];
			if (!A.bEnabled) { Note(Out, "Articulated Part con la parte spenta: nascondere le parti non si sa fare (la parte resta)"); }
			if (A.bX) { SetAxis(P, Models::EMotion::X, A.X); }
			if (A.bY) { SetAxis(P, Models::EMotion::Y, A.Y); }
			if (A.bZ) { SetAxis(P, Models::EMotion::Z, A.Z); }
			if (A.bRoll) { SetAxis(P, Models::EMotion::Roll, A.Roll); }
			if (A.bPitch) { SetAxis(P, Models::EMotion::Pitch, A.Pitch); }
			if (A.bYaw) { SetAxis(P, Models::EMotion::Yaw, A.Yaw); }
		}

		void ApplyShortPart(const FShortArticulatedPart& A)
		{
			Models::EMotion Motion;
			if (MotionFromDof(A.Dof1, Motion)) { SetAxis(Cache[A.Entity].Parts[A.Part1], Motion, A.Value1); }
			if (MotionFromDof(A.Dof2, Motion)) { SetAxis(Cache[A.Entity].Parts[A.Part2], Motion, A.Value2); }
		}

		void ApplyComponent(const FComponentControl& Cc, FOutput& Out)
		{
			if (Cc.Class != ComponentClass::Entity)
			{
				Note(Out, "Component Control di classe " + std::to_string(Cc.Class) + ": non gestito");
				return;
			}
			auto It = Cache.find(Cc.Instance);
			if (It == Cache.end()) { return; }
			Entities::FEntityAppearance& A = It->second.Appearance;
			switch (Cc.Component)
			{
			case EntityComponent::Damage: A.Damage = static_cast<uint8_t>(std::min<uint8_t>(Cc.State, 3)); break;
			case EntityComponent::Engine: A.bEngineOn = Cc.State != 0; break;
			case EntityComponent::Lights:
				A.bNavLights = (Cc.State & 1u) != 0;
				A.bAntiCollision = (Cc.State & 2u) != 0;
				A.bLandingLights = (Cc.State & 4u) != 0;
				A.bHeadLights = (Cc.State & 8u) != 0;
				A.bTailLights = (Cc.State & 16u) != 0;
				A.bBrakeLights = (Cc.State & 32u) != 0;
				A.bLightsKnown = true;
				break;
			case EntityComponent::Smoke: A.bSmoke = Cc.State != 0; break;
			case EntityComponent::Flames: A.bFlames = Cc.State != 0; break;
			case EntityComponent::Frozen: A.bFrozen = Cc.State != 0; break;
			default:
				Note(Out, "componente di entita' " + std::to_string(Cc.Component) + ": non gestito (0 danno, 1 motore, 2 luci, 3 fumo, 4 fiamme, 5 fermo)");
				return;
			}
			It->second.bAppearanceSet = true;
			FEntityUpdate& U = PendingFor(Cc.Instance);
			U.Appearance = A;
			U.bHasAppearance = true;
		}

		void ApplyEnvironment(const FMessage& M, FOutput& Out)
		{
			if (M.bHasCelestial)
			{
				FSkyTime T;
				T.bValid = true;
				T.Hour = std::min<uint8_t>(M.Celestial.Hour, 23) + std::min<uint8_t>(M.Celestial.Minute, 59) / 60.0;
				T.bDateValid = M.Celestial.bDateValid && DecodeDate(M.Celestial.Date, T.Year, T.Month, T.Day);
				if (!T.bDateValid) { T.Year = Sky.Year; T.Month = Sky.Month; T.Day = Sky.Day; }
				T.bSun = M.Celestial.bSun;
				T.bMoon = M.Celestial.bMoon;
				T.bStars = M.Celestial.bStars;
				T.StarIntensity = std::clamp(static_cast<double>(M.Celestial.StarIntensity) * 0.01, 0.0, 1.0);
				if (!M.Celestial.bEphemeris) { Note(Out, "Celestial Sphere senza effemeridi: il cielo segue comunque l'ora"); }
				Out.bSkyTimeChanged = T != Sky;
				Sky = T;
			}
			if (M.bHasAtmosphere)
			{
				FAtmosphereState A;
				A.bValid = true;
				A.VisibilityM = std::max(1.0, static_cast<double>(M.Atmosphere.Visibility));
				A.TemperatureC = M.Atmosphere.AirTemperature;
				A.HumidityPercent = M.Atmosphere.Humidity;
				A.WindSpeedMs = std::max(0.0, static_cast<double>(M.Atmosphere.WindSpeed));
				A.WindFromDeg = M.Atmosphere.WindDirection;
				A.VerticalWindMs = M.Atmosphere.VerticalWind;
				A.PressureHpa = M.Atmosphere.Pressure;
				Out.bAtmosphereChanged = A != Air;
				Air = A;
			}
			bool bTouched = false;
			for (const FWeatherControl& Control : M.Weather)
			{
				if (Control.Scope != 0) { Note(Out, "meteo regionale o di un'entita': ignorato (solo quello globale)"); continue; }
				if (Control.Layer >= WeatherLayer::Count) { Note(Out, "strato del meteo " + std::to_string(Control.Layer) + ": sconosciuto"); continue; }
				if (Control.bEnabled && (Control.Layer == WeatherLayer::Sand || Control.Layer == WeatherLayer::Dust))
				{
					Note(Out, "sabbia e polvere: non disegnate");
				}
				Layers[Control.Layer] = Control;
				bLayerKnown[Control.Layer] = true;
				bTouched = true;
			}
			if (bTouched)
			{
				const FWeatherState Summary = SummarizeWeather(Layers, bLayerKnown);
				Out.bWeatherChanged = Summary != WeatherNow;
				WeatherNow = Summary;
			}
		}

		FView& ViewFor(uint16_t Id)
		{
			auto It = ViewMap.find(Id);
			if (It == ViewMap.end())
			{
				FView V;
				V.View = Id;
				It = ViewMap.emplace(Id, V).first;
			}
			return It->second;
		}

		void QueueRequests(const FMessage& M, FOutput& Out)
		{
			std::set<std::pair<int, uint16_t>> Fresh;
			for (const FHatHotRequest& H : M.HatHot)
			{
				Out.HatHot.push_back(H);
				Fresh.insert({ 0, H.Id });
				Remember(0, H.Id, H.UpdatePeriod, [&](FPeriodic& P) { P.HatHotRequest = H; });
			}
			for (const FLosSegmentRequest& L : M.LosSegments)
			{
				Out.LosSegments.push_back(L);
				Fresh.insert({ 1, L.Id });
				Remember(1, L.Id, L.UpdatePeriod, [&](FPeriodic& P) { P.SegmentRequest = L; });
				if (L.Mask != 0 || L.Alpha != 0) { Note(Out, "linee di vista: maschera dei materiali e soglia alpha ignorate"); }
			}
			for (const FLosVectorRequest& L : M.LosVectors)
			{
				Out.LosVectors.push_back(L);
				Fresh.insert({ 2, L.Id });
				Remember(2, L.Id, L.UpdatePeriod, [&](FPeriodic& P) { P.VectorRequest = L; });
				if (L.Mask != 0 || L.Alpha != 0) { Note(Out, "linee di vista: maschera dei materiali e soglia alpha ignorate"); }
			}
			// Le periodiche: ogni Period messaggi (CIGI conta i frame dell'IG; host e IG vanno insieme).
			for (auto& Pair : Periodic)
			{
				if (Fresh.count(Pair.first) > 0) { continue; }
				FPeriodic& P = Pair.second;
				if (P.Countdown > 1) { --P.Countdown; continue; }
				P.Countdown = P.Period;
				if (P.Kind == 0) { Out.HatHot.push_back(P.HatHotRequest); }
				else if (P.Kind == 1) { Out.LosSegments.push_back(P.SegmentRequest); }
				else { Out.LosVectors.push_back(P.VectorRequest); }
			}
		}

		template <typename FunctionType>
		void Remember(int Kind, uint16_t Id, uint8_t Period, FunctionType&& Fill)
		{
			const std::pair<int, uint16_t> Key{ Kind, Id };
			if (Period == 0) { Periodic.erase(Key); return; }
			FPeriodic& P = Periodic[Key];
			P.Kind = Kind;
			P.Period = Period;
			P.Countdown = Period;
			Fill(P);
		}

		void StopQuietMovers()
		{
			for (auto& Pair : Cache)
			{
				FEntityCache& C = Pair.second;
				if (!C.bMovingByDifference || C.bUpdatedNow || Sim - C.State.Time <= Settings.StopAfterSeconds) { continue; }
				C.bMovingByDifference = false;
				C.State.Velocity = FEcef{};
				C.State.Time = Sim;
				FillState(PendingFor(Pair.first), Pair.first, C, Entities::EDeadReckoning::Static);
			}
		}

		void KeepAlive()
		{
			for (auto& Pair : Cache)
			{
				FEntityCache& C = Pair.second;
				if (!C.bActive) { continue; }
				bool bParts = false;
				for (const auto& Part : C.Parts) { bParts = bParts || Part.second.bChanged; }
				if (bParts || Now - C.LastEmittedSeconds >= Settings.KeepAliveSeconds) { PendingFor(Pair.first); }
			}
		}

		void Flush(FOutput& Out)
		{
			for (auto& Pair : Pending)
			{
				auto It = Cache.find(Pair.first);
				if (It == Cache.end() || !It->second.bActive) { continue; }
				FEntityCache& C = It->second;
				FEntityUpdate& U = Pair.second;
				for (auto& Part : C.Parts)
				{
					FPartState& P = Part.second;
					if (!P.bChanged && !U.bHasState) { continue; }
					// Con uno stato (anche un'entita' appena nata) si rimandano tutte: il registro le tiene per chiave.
					for (int I = 0; I < Models::MotionCount; ++I)
					{
						if (!P.bHas[I]) { continue; }
						Models::FArticulationValue V;
						V.Source = Models::EArticulationSource::Cigi;
						V.Id = Part.first;
						V.Motion = static_cast<Models::EMotion>(I);
						V.Value = P.Value[I];
						U.Articulations.push_back(V);
					}
					P.bChanged = false;
				}
				// Con lo stato anche l'aspetto gia' detto: un'entita' che rinasce (inattiva -> attiva) lo ritrova.
				if (U.bHasState && C.bAppearanceSet && !U.bHasAppearance)
				{
					U.Appearance = C.Appearance;
					U.bHasAppearance = true;
				}
				C.LastEmittedSeconds = Now;
				Out.Updates.push_back(U);
			}
			Pending.clear();
		}

		void Note(FOutput& Out, const std::string& Text)
		{
			if (Noted.insert(Text).second) { Out.Notes.push_back(Text); }
		}

		FSettings Settings;
		std::map<uint16_t, FEntityCache> Cache;
		std::map<uint16_t, FEntityUpdate> Pending;
		std::map<std::pair<int, uint16_t>, FPeriodic> Periodic;
		std::map<uint16_t, FView> ViewMap;
		std::map<uint32_t, FCollisionSegment> SegmentMap;
		FWeatherControl Layers[WeatherLayer::Count];
		bool bLayerKnown[WeatherLayer::Count] = {};
		FSkyTime Sky;
		FAtmosphereState Air;
		FWeatherState WeatherNow;
		std::set<std::string> Noted;
		FStats Counters;
		double Now = 0.0, Sim = 0.0;
		bool bHaveStamp = false;
		uint32_t LastStamp = 0, StampWraps = 0;
		uint32_t HostFrame = 0;
		uint8_t CurrentMode = 0;
		int8_t CurrentDatabase = 0;
		bool bSeenIgControl = false;
		bool bGlobalExtrapolation = false;
	};

	// =========================================================================
	//  Le risposte
	// =========================================================================

	/** Il primo colpo di un segmento contro il mondo. */
	struct FHit
	{
		bool bEntity = false;
		uint16_t Entity = 0;
		FEcef Point;
		/** Unitario, ECEF. */
		FEcef Normal;
		uint32_t Material = 0;
	};

	/** Il mondo, visto dalle risposte: lo da' lo strato Unreal (o un test). */
	struct FWorld
	{
		/** L'ondulazione del geoide (m) nel punto; vuota: zero. */
		std::function<double(double LatDeg, double LonDeg)> Undulation;
		/** La quota ELLISSOIDICA del terreno; false dove non c'e'. */
		Entities::FGroundSampler Ground;
		/** La posa disegnata di un'entita' CIGI (ECEF, corpo -> ECEF); false se non c'e'. */
		std::function<bool(uint16_t Entity, FEcef& OutPosition, FQuatD& OutOrientation)> EntityPose;
		/** Il primo colpo da From a To (terreno ed entita'), saltando IgnoreEntity (< 0: nessuna). */
		std::function<bool(const FEcef& From, const FEcef& To, int32_t IgnoreEntity, FHit& OutHit)> Trace;
	};

	namespace Detail
	{
		inline double UndulationOf(const FWorld& World, double LatDeg, double LonDeg)
		{
			return World.Undulation ? World.Undulation(LatDeg, LonDeg) : 0.0;
		}

		/** Un punto della domanda in ECEF: geodetico (quota sul mare) o spostamento nel corpo di un'entita'. */
		inline bool PointOf(const FWorld& World, bool bEntityRelative, uint16_t Entity, double A, double B, double C, FEcef& Out)
		{
			if (bEntityRelative)
			{
				FEcef Position;
				FQuatD Orientation;
				if (!World.EntityPose || !World.EntityPose(Entity, Position, Orientation)) { return false; }
				Out = Position + Orientation.Rotate(FEcef{ A, B, C });
				return true;
			}
			if (!(A >= -90.0 && A <= 90.0) || !std::isfinite(B) || !std::isfinite(C)) { return false; }
			Out = Core::GeodeticToEcef(FGeodetic::FromDegrees(A, B, C + UndulationOf(World, A, B)), Core::WGS84);
			return true;
		}

		/** Un punto in ECEF -> come lo vuole la risposta: geodetico sul mare, o negli assi di un'entita'. */
		inline bool ExpressPoint(const FWorld& World, const FEcef& Point, bool bEntityRelative, uint16_t Entity, double (&Out)[3])
		{
			if (bEntityRelative)
			{
				FEcef Position;
				FQuatD Orientation;
				if (!World.EntityPose || !World.EntityPose(Entity, Position, Orientation)) { return false; }
				const FEcef Local = Orientation.Conjugate().Rotate(Point - Position);
				Out[0] = Local.X; Out[1] = Local.Y; Out[2] = Local.Z;
				return true;
			}
			const FGeodetic G = Core::EcefToGeodetic(Point, Core::WGS84);
			Out[0] = G.LatDeg();
			Out[1] = G.LonDeg();
			Out[2] = G.HeightM - UndulationOf(World, Out[0], Out[1]);
			return true;
		}

		/** La normale come la vuole CIGI: azimut dal nord (0..360) ed elevazione sull'orizzonte, gradi. */
		inline void NormalAngles(const FEcef& Point, const FEcef& Normal, float& OutAzimuth, float& OutElevation)
		{
			const FGeodetic G = Core::EcefToGeodetic(Point, Core::WGS84);
			const FEcef Ned = Entities::EcefToNed(G.LatRad, G.LonRad, Normal);
			double Azimuth = std::atan2(Ned.Y, Ned.X) * Core::RadToDeg;
			if (Azimuth < 0.0) { Azimuth += 360.0; }
			OutAzimuth = static_cast<float>(Azimuth);
			OutElevation = static_cast<float>(std::atan2(-Ned.Z, std::hypot(Ned.X, Ned.Y)) * Core::RadToDeg);
		}
	}

	/** HAT (altezza sul terreno) e HOT (quota del terreno sul mare) per una domanda. */
	inline FHatHotResponse AnswerHatHot(const FHatHotRequest& Q, const FWorld& World, uint32_t HostFrame)
	{
		FHatHotResponse R;
		R.Id = Q.Id;
		R.HostFrameLsn = static_cast<uint8_t>(HostFrame & 15u);
		R.bExtended = Q.Type == 2;
		R.Type = Q.Type == 1 ? 1 : 0;
		FEcef Point;
		if (!Detail::PointOf(World, Q.bEntityCoordinates, Q.Entity, Q.LatOrX, Q.LonOrY, Q.AltOrZ, Point) || !World.Ground) { return R; }
		const FGeodetic G = Core::EcefToGeodetic(Point, Core::WGS84);
		double Terrain = 0.0;
		if (!World.Ground(G.LatDeg(), G.LonDeg(), Terrain)) { return R; }
		const double N = Detail::UndulationOf(World, G.LatDeg(), G.LonDeg());
		R.bValid = true;
		R.Hot = Terrain - N;
		R.Hat = (G.HeightM - N) - R.Hot;
		R.Height = R.Type == 1 ? R.Hot : R.Hat;
		if (R.bExtended)
		{
			const FEcef Normal = Entities::TerrainNormal(G.LatRad, G.LonRad, World.Ground, 5.0);
			Detail::NormalAngles(Point, Normal, R.NormalAzimuth, R.NormalElevation);
		}
		return R;
	}

	namespace Detail
	{
		inline FLosResponse AnswerLos(uint16_t Id, bool bExtended, bool bResponseEntity, uint16_t ResponseEntity, const FEcef& Origin,
			const FEcef& Start, const FEcef& End, int32_t Ignore, const FWorld& World, uint32_t HostFrame)
		{
			FLosResponse R;
			R.Id = Id;
			R.bExtended = bExtended;
			R.HostFrameLsn = static_cast<uint8_t>(HostFrame & 15u);
			R.Count = 1;
			if (!World.Trace) { return R; }
			R.bValid = true;
			FHit Hit;
			if (!World.Trace(Start, End, Ignore, Hit))
			{
				R.bVisible = true;
				return R;
			}
			R.bVisible = false;
			R.bRangeValid = true;
			R.Range = (Hit.Point - Origin).Length();
			R.bEntityValid = Hit.bEntity;
			R.Entity = Hit.bEntity ? Hit.Entity : 0;
			R.Material = Hit.Material;
			if (bExtended)
			{
				if (!ExpressPoint(World, Hit.Point, bResponseEntity, ResponseEntity, R.Point)) { ExpressPoint(World, Hit.Point, false, 0, R.Point); }
				NormalAngles(Hit.Point, Hit.Normal, R.NormalAzimuth, R.NormalElevation);
			}
			return R;
		}
	}

	/** Una linea di vista fra due punti: visibile se niente la taglia; se no la distanza dal primo colpo. */
	inline FLosResponse AnswerLosSegment(const FLosSegmentRequest& Q, const FWorld& World, uint32_t HostFrame)
	{
		FEcef A, B;
		const uint16_t DestinationOwner = Q.bDestinationEntityValid ? Q.DestinationEntity : Q.SourceEntity;
		if (!Detail::PointOf(World, Q.bSourceEntity, Q.SourceEntity, Q.Source[0], Q.Source[1], Q.Source[2], A)
			|| !Detail::PointOf(World, Q.bDestinationEntity, DestinationOwner, Q.Destination[0], Q.Destination[1], Q.Destination[2], B))
		{
			FLosResponse R;
			R.Id = Q.Id;
			R.bExtended = Q.bExtended;
			R.HostFrameLsn = static_cast<uint8_t>(HostFrame & 15u);
			return R;
		}
		return Detail::AnswerLos(Q.Id, Q.bExtended, Q.bResponseEntity, Q.SourceEntity, A, A, B, Q.bSourceEntity ? Q.SourceEntity : -1, World, HostFrame);
	}

	/** Una linea di vista lungo una direzione (azimut ed elevazione), fra la distanza minima e la massima. */
	inline FLosResponse AnswerLosVector(const FLosVectorRequest& Q, const FWorld& World, uint32_t HostFrame)
	{
		FEcef A;
		FLosResponse Invalid;
		Invalid.Id = Q.Id;
		Invalid.bExtended = Q.bExtended;
		Invalid.HostFrameLsn = static_cast<uint8_t>(HostFrame & 15u);
		if (!Detail::PointOf(World, Q.bSourceEntity, Q.SourceEntity, Q.Source[0], Q.Source[1], Q.Source[2], A)) { return Invalid; }
		const double Az = Q.Azimuth * Core::DegToRad, El = Q.Elevation * Core::DegToRad;
		const FEcef Local{ std::cos(El) * std::cos(Az), std::cos(El) * std::sin(Az), -std::sin(El) };
		FEcef Direction;
		if (Q.bSourceEntity)
		{
			FEcef Position;
			FQuatD Orientation;
			if (!World.EntityPose || !World.EntityPose(Q.SourceEntity, Position, Orientation)) { return Invalid; }
			Direction = Orientation.Rotate(Local);
		}
		else
		{
			const FGeodetic G = Core::EcefToGeodetic(A, Core::WGS84);
			Direction = Entities::NedToEcef(G.LatRad, G.LonRad, Local);
		}
		const double MinRange = std::max(0.0f, Q.MinRange);
		const double MaxRange = std::max(static_cast<double>(Q.MaxRange), MinRange);
		return Detail::AnswerLos(Q.Id, Q.bExtended, Q.bResponseEntity, Q.SourceEntity, A, A + Direction * MinRange, A + Direction * MaxRange,
			Q.bSourceEntity ? Q.SourceEntity : -1, World, HostFrame);
	}

	/** I segmenti di collisione accesi contro il mondo: una notifica per segmento che tocca qualcosa. */
	inline std::vector<FCollisionNotification> CheckCollisionSegments(const std::map<uint32_t, FCollisionSegment>& Segments, const FWorld& World)
	{
		std::vector<FCollisionNotification> Out;
		if (!World.Trace || !World.EntityPose) { return Out; }
		for (const auto& Pair : Segments)
		{
			const FCollisionSegment& S = Pair.second;
			if (!S.bEnabled) { continue; }
			FEcef Position;
			FQuatD Orientation;
			if (!World.EntityPose(S.Entity, Position, Orientation)) { continue; }
			const FEcef P1 = Position + Orientation.Rotate(FEcef{ S.X1, S.Y1, S.Z1 });
			const FEcef P2 = Position + Orientation.Rotate(FEcef{ S.X2, S.Y2, S.Z2 });
			FHit Hit;
			if (!World.Trace(P1, P2, S.Entity, Hit)) { continue; }
			FCollisionNotification N;
			N.Entity = S.Entity;
			N.Segment = S.Segment;
			N.bEntity = Hit.bEntity;
			N.Contacted = Hit.bEntity ? Hit.Entity : 0;
			N.Material = Hit.Material;
			N.Distance = static_cast<float>((Hit.Point - P1).Length());
			Out.push_back(N);
		}
		return Out;
	}
}
