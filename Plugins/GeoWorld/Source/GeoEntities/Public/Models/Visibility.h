// =============================================================================
//  Visibility.h -- Le luci delle entita', vedere da lontano, l'assetto sul
//  terreno e sulle onde. STRATO: C++ PURO.
//
//  docs/modelli-design.md, sezione 10 (M7).
//
//  LE LUCI. Di notte, senza luci, le entita' sono invisibili. Ognuna ha le
//  sue, come vogliono le regole:
//    - un AEREO: navigazione rossa a sinistra, verde a destra, bianca in coda;
//      l'anticollisione rossa che lampeggia sopra e sotto; i flash bianchi
//      alle estremita' delle ali; i fari di atterraggio;
//    - un VEICOLO: i fari bianchi davanti, le luci rosse dietro, gli stop;
//    - una NAVE: la luce di testa d'albero bianca, quelle di via rossa a
//      sinistra e verde a dritta, quella di poppa bianca;
//    - e i PUNTI LUCE del modello (OpenFlight, glTF), cosi' come sono.
//  Le accende il protocollo (i bit di aspetto di DIS) o, se tace, la notte.
//  Si disegnano come puntini luminosi con una DIMENSIONE MINIMA IN PIXEL
//  (come i lampioni e le stelle): una luce a 10 km resta un puntino, non
//  sparisce. I fari che illuminano davvero (atterraggio, auto) diventano
//  luci di Unreal solo per le entita' vicine.
//
//  DA LONTANO. Un aereo a 20 km e' piu' piccolo di un pixel: sparirebbe. Sotto
//  pochi pixel si disegna un puntino (ProjectedPixels, MinimumPixelDiameter).
//
//  L'ASSETTO. Un'auto appoggiata segue la quota ma non la pendenza: con la
//  quota del suolo in quattro punti (davanti e dietro, a sinistra e a
//  destra) si trova il piano (GroundPlane) e da li' beccheggio e rollio. Una
//  nave sulle onde fa lo stesso con l'altezza delle onde: il sussulto e' la
//  media, e uno scafo lungo media da solo le onde corte.
//
//  LE SCIE di condensazione (ContrailForms): con il criterio di
//  Schmidt-Appleman ridotto all'osso, sotto i -40 gradi un motore a getto
//  lascia la scia (l'umidita' non la sappiamo: e' la soglia dell'aria secca).
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "Models/Json.h"
#include "Models/ModelRig.h"

namespace GeoWorld::Models
{
	enum class ELightKind : uint8_t { NavLeft, NavRight, NavTail, Beacon, Strobe, Landing, Head, Tail, Brake, Masthead, Model };

	inline const char* LightKindName(ELightKind Kind)
	{
		switch (Kind)
		{
		case ELightKind::NavLeft: return "navigazione sinistra";
		case ELightKind::NavRight: return "navigazione destra";
		case ELightKind::NavTail: return "navigazione coda";
		case ELightKind::Beacon: return "anticollisione";
		case ELightKind::Strobe: return "flash";
		case ELightKind::Landing: return "atterraggio";
		case ELightKind::Head: return "faro";
		case ELightKind::Tail: return "luce posteriore";
		case ELightKind::Brake: return "stop";
		case ELightKind::Masthead: return "testa d'albero";
		default: return "punto luce";
		}
	}

	struct FEntityLight
	{
		ELightKind Kind = ELightKind::Model;
		/** Nella radice del modello (avanti, destra, alto), metri. */
		double Position[3] = { 0, 0, 0 };
		/** Il colore (lineare) e il diametro vero del bagliore (m). */
		double Colour[3] = { 1, 1, 1 };
		double Size = 0.3;
		/** Lampeggio: il periodo (s; 0 fissa), quanto resta accesa, lo sfasamento. */
		double FlashPeriod = 0.0;
		double FlashOn = 0.0;
		double FlashOffset = 0.0;
		/** Un faro che illumina davvero (atterraggio, auto): una luce di Unreal quando e' vicino. */
		bool bCastLight = false;
	};

	struct FLightModel
	{
		std::vector<FEntityLight> Lights;
		bool bFromDescriptor = false;
		std::vector<std::string> Warnings;
	};

	/** Che cosa e' acceso: dal protocollo (DIS) o, se il protocollo tace, dalla notte. */
	struct FLightSwitches
	{
		bool bNavigation = false;
		bool bAntiCollision = false;
		bool bLanding = false;
		bool bHead = false;
		bool bTail = false;
		bool bBrake = false;
	};

	namespace VisibilityDetail
	{
		inline FEntityLight Light(ELightKind Kind, double X, double Y, double Z, double R, double G, double B, double Size)
		{
			FEntityLight L;
			L.Kind = Kind;
			L.Position[0] = X; L.Position[1] = Y; L.Position[2] = Z;
			L.Colour[0] = R; L.Colour[1] = G; L.Colour[2] = B;
			L.Size = Size;
			return L;
		}
	}

	/**
	 * Le luci di serie, per tipo e dominio di DIS (Kind 1 piattaforma: Domain
	 * 1 terra, 2 aria, 3 mare), messe sul contenitore del modello (avanti,
	 * destra, alto; metri). Gli altri: nessuna (solo i punti luce del modello).
	 */
	inline FLightModel DefaultLights(uint8_t Kind, uint8_t Domain, const double Min[3], const double Max[3])
	{
		using VisibilityDetail::Light;
		FLightModel M;
		const double Cx = 0.5 * (Min[0] + Max[0]), Midz = 0.5 * (Min[2] + Max[2]), H = Max[2] - Min[2];
		if (Kind == 1 && Domain == 2)
		{
			M.Lights.push_back(Light(ELightKind::NavLeft, Cx, Min[1], Midz, 1.0, 0.05, 0.02, 0.4));
			M.Lights.push_back(Light(ELightKind::NavRight, Cx, Max[1], Midz, 0.05, 1.0, 0.1, 0.4));
			M.Lights.push_back(Light(ELightKind::NavTail, Min[0], 0.0, Midz, 1.0, 1.0, 1.0, 0.35));
			FEntityLight Top = Light(ELightKind::Beacon, Cx, 0.0, Max[2], 1.0, 0.03, 0.02, 0.5);
			Top.FlashPeriod = 1.0;
			Top.FlashOn = 0.15;
			M.Lights.push_back(Top);
			FEntityLight Bottom = Top;
			Bottom.Position[2] = Min[2];
			Bottom.FlashOffset = 0.5;
			M.Lights.push_back(Bottom);
			for (const double Y : { Min[1], Max[1] })
			{
				FEntityLight Strobe = Light(ELightKind::Strobe, Cx - 0.1 * (Max[0] - Min[0]), Y, Midz, 1.0, 1.0, 1.0, 0.6);
				Strobe.FlashPeriod = 1.2;
				Strobe.FlashOn = 0.06;
				M.Lights.push_back(Strobe);
			}
			FEntityLight Landing = Light(ELightKind::Landing, Max[0] - 0.1 * (Max[0] - Min[0]), 0.0, Min[2] + 0.25 * H, 1.0, 0.97, 0.9, 0.6);
			Landing.bCastLight = true;
			M.Lights.push_back(Landing);
		}
		else if (Kind == 1 && Domain == 1)
		{
			for (const double Side : { -1.0, 1.0 })
			{
				const double Y = Side * 0.35 * (Max[1] - Min[1]);
				FEntityLight Head = Light(ELightKind::Head, Max[0], Y, Min[2] + 0.4 * H, 1.0, 0.95, 0.85, 0.25);
				Head.bCastLight = true;
				M.Lights.push_back(Head);
				M.Lights.push_back(Light(ELightKind::Tail, Min[0], Y * 1.1, Min[2] + 0.45 * H, 0.8, 0.02, 0.02, 0.2));
				M.Lights.push_back(Light(ELightKind::Brake, Min[0], Y * 1.1, Min[2] + 0.5 * H, 1.0, 0.02, 0.02, 0.25));
			}
		}
		else if (Kind == 1 && Domain == 3)
		{
			M.Lights.push_back(Light(ELightKind::Masthead, Cx + 0.2 * (Max[0] - Min[0]), 0.0, Max[2], 1.0, 1.0, 0.95, 0.6));
			M.Lights.push_back(Light(ELightKind::NavLeft, Cx, Min[1], Min[2] + 0.7 * H, 1.0, 0.05, 0.02, 0.5));
			M.Lights.push_back(Light(ELightKind::NavRight, Cx, Max[1], Min[2] + 0.7 * H, 0.05, 1.0, 0.1, 0.5));
			M.Lights.push_back(Light(ELightKind::NavTail, Min[0], 0.0, Min[2] + 0.5 * H, 1.0, 1.0, 0.95, 0.5));
		}
		return M;
	}

	/** I punti luce del modello (OpenFlight, glTF): accesi con le luci di navigazione, del loro colore. */
	inline void AddModelLightPoints(const FModelRig& Rig, FLightModel& Out)
	{
		const FRigState Rest = DefaultRigState(Rig);
		for (const FRigLight& L : Rig.Lights)
		{
			const double Local[3] = { L.P[0], L.P[1], L.P[2] };
			double Root[3];
			PartToRoot(Rig, Rest, L.Part).ApplyPoint(Local, Root);
			FEntityLight E = VisibilityDetail::Light(ELightKind::Model, Root[0], Root[1], Root[2], L.Rgba[0] / 255.0, L.Rgba[1] / 255.0, L.Rgba[2] / 255.0, 0.25);
			// I colori del file sono sRGB: al quadrato, lineari (come i vertici).
			for (double& C : E.Colour) { C *= C; }
			Out.Lights.push_back(E);
		}
	}

	/**
	 * La sezione "lights" del descrittore: le luci al posto di quelle di
	 * serie, coordinate del rig.
	 *
	 *   "lights": [ { "kind": "nav_left", "position": [0, -5.2, 1.1] },
	 *               { "kind": "beacon", "position": [1, 0, 3], "flash": [1.0, 0.15], "colour": [1, 0, 0] },
	 *               { "kind": "landing", "position": [6, 0, 0.5], "cast": true } ]
	 *
	 * kind: nav_left, nav_right, nav_tail, beacon, strobe, landing, head,
	 * tail, brake, masthead, point. False se la sezione non c'e'.
	 */
	inline bool ParseLightSection(const Json::FValue& Section, FLightModel& Out)
	{
		Out = FLightModel{};
		if (!Section.IsArray()) { return false; }
		Out.bFromDescriptor = true;
		struct FKindName { const char* Name; ELightKind Kind; double R, G, B; };
		static const FKindName Kinds[] = {
			{ "nav_left", ELightKind::NavLeft, 1.0, 0.05, 0.02 }, { "nav_right", ELightKind::NavRight, 0.05, 1.0, 0.1 },
			{ "nav_tail", ELightKind::NavTail, 1, 1, 1 }, { "beacon", ELightKind::Beacon, 1.0, 0.03, 0.02 },
			{ "strobe", ELightKind::Strobe, 1, 1, 1 }, { "landing", ELightKind::Landing, 1.0, 0.97, 0.9 },
			{ "head", ELightKind::Head, 1.0, 0.95, 0.85 }, { "tail", ELightKind::Tail, 0.8, 0.02, 0.02 },
			{ "brake", ELightKind::Brake, 1.0, 0.02, 0.02 }, { "masthead", ELightKind::Masthead, 1, 1, 0.95 },
			{ "point", ELightKind::Model, 1, 1, 1 } };
		for (size_t I = 0; I < Section.Size(); ++I)
		{
			const Json::FValue& J = Section[I];
			const std::string Where = "lights[" + std::to_string(I) + "]";
			const std::string KindText = J["kind"].StringOr("point");
			const FKindName* Found = nullptr;
			for (const FKindName& K : Kinds) { if (KindText == K.Name) { Found = &K; } }
			if (!Found) { Out.Warnings.push_back(Where + ": 'kind' sconosciuto '" + KindText + "'"); continue; }
			const Json::FValue& P = J["position"];
			if (!P.IsArray() || P.Size() != 3) { Out.Warnings.push_back(Where + ": manca 'position' [x, y, z]"); continue; }
			FEntityLight L = VisibilityDetail::Light(Found->Kind, P[0].NumberOr(0), P[1].NumberOr(0), P[2].NumberOr(0), Found->R, Found->G, Found->B, J["size"].NumberOr(0.4));
			const Json::FValue& C = J["colour"].IsArray() ? J["colour"] : J["color"];
			if (C.IsArray() && C.Size() == 3) { for (size_t K = 0; K < 3; ++K) { L.Colour[K] = std::clamp(C[K].NumberOr(1.0), 0.0, 1.0); } }
			const Json::FValue& Flash = J["flash"];
			if (Flash.IsArray() && Flash.Size() >= 2) { L.FlashPeriod = std::max(0.0, Flash[0].NumberOr(0)); L.FlashOn = std::max(0.0, Flash[1].NumberOr(0)); }
			else if (Found->Kind == ELightKind::Beacon) { L.FlashPeriod = 1.0; L.FlashOn = 0.15; }
			else if (Found->Kind == ELightKind::Strobe) { L.FlashPeriod = 1.2; L.FlashOn = 0.06; }
			if (Flash.IsArray() && Flash.Size() >= 3) { L.FlashOffset = Flash[2].NumberOr(0); }
			L.bCastLight = J["cast"].BoolOr(Found->Kind == ELightKind::Landing || Found->Kind == ELightKind::Head);
			Out.Lights.push_back(L);
		}
		return true;
	}

	/** Accesa adesso? Il gruppo deve essere acceso, e se lampeggia deve essere nel suo momento. */
	inline bool IsLightOn(const FEntityLight& L, const FLightSwitches& S, double Time)
	{
		bool bGroup = false;
		switch (L.Kind)
		{
		case ELightKind::NavLeft: case ELightKind::NavRight: case ELightKind::NavTail: case ELightKind::Masthead: case ELightKind::Model: bGroup = S.bNavigation; break;
		case ELightKind::Beacon: case ELightKind::Strobe: bGroup = S.bAntiCollision; break;
		case ELightKind::Landing: bGroup = S.bLanding; break;
		case ELightKind::Head: bGroup = S.bHead; break;
		case ELightKind::Tail: bGroup = S.bTail; break;
		case ELightKind::Brake: bGroup = S.bBrake; break;
		}
		if (!bGroup) { return false; }
		if (L.FlashPeriod <= 0.0) { return true; }
		double Phase = std::fmod(Time + L.FlashOffset * L.FlashPeriod, L.FlashPeriod);
		if (Phase < 0.0) { Phase += L.FlashPeriod; }
		return Phase < L.FlashOn;
	}

	/**
	 * Quando il protocollo non dice niente delle luci (CIGI, la memoria
	 * condivisa senza aspetto): di notte navigazione, anticollisione, fari e
	 * luci posteriori; gli aerei bassi e lenti anche i fari di atterraggio.
	 */
	inline FLightSwitches NightLightSwitches(bool bNight, bool bAircraftLowSlow)
	{
		FLightSwitches S;
		S.bNavigation = bNight;
		S.bAntiCollision = true;  // l'anticollisione e' accesa anche di giorno
		S.bHead = bNight;
		S.bTail = bNight;
		S.bLanding = bNight && bAircraftLowSlow;
		return S;
	}

	/** Quanti pixel e' alto un oggetto di SizeM a DistanceM, con il campo verticale FovDeg su ViewportPx pixel. */
	inline double ProjectedPixels(double SizeM, double DistanceM, double FovDeg, double ViewportPx)
	{
		const double Span = 2.0 * std::max(DistanceM, 1e-3) * std::tan(0.5 * std::clamp(FovDeg, 1.0, 170.0) * 3.14159265358979323846 / 180.0);
		return SizeM / Span * ViewportPx;
	}

	/** Il diametro (m) che a DistanceM e' alto Pixels pixel. */
	inline double MinimumPixelDiameter(double DistanceM, double FovDeg, double ViewportPx, double Pixels)
	{
		const double Span = 2.0 * std::max(DistanceM, 1e-3) * std::tan(0.5 * std::clamp(FovDeg, 1.0, 170.0) * 3.14159265358979323846 / 180.0);
		return Pixels * Span / std::max(ViewportPx, 1.0);
	}

	/**
	 * Il piano per quattro punti (davanti a sinistra, davanti a destra,
	 * dietro a sinistra, dietro a destra) a +-HalfLength avanti e
	 * +-HalfWidth di lato, con le loro quote: la quota del centro, il
	 * beccheggio (positivo se il davanti e' piu' alto) e il rollio
	 * (convenzione di DIS: positivo se la destra e' piu' BASSA), in gradi.
	 * I minimi quadrati di z = a + b x + c y su quei quattro punti.
	 */
	inline void GroundPlane(const double Heights[4], double HalfLength, double HalfWidth, double& OutHeight, double& OutPitchDeg, double& OutRollDeg)
	{
		const double FL = Heights[0], FR = Heights[1], RL = Heights[2], RR = Heights[3];
		OutHeight = 0.25 * (FL + FR + RL + RR);
		const double B = HalfLength > 1e-6 ? ((FL + FR) - (RL + RR)) / (4.0 * HalfLength) : 0.0;
		const double C = HalfWidth > 1e-6 ? ((FR + RR) - (FL + RL)) / (4.0 * HalfWidth) : 0.0;
		OutPitchDeg = std::atan(B) * 180.0 / 3.14159265358979323846;
		OutRollDeg = -std::atan(C) * 180.0 / 3.14159265358979323846;
	}

	/** Il criterio di Schmidt-Appleman con l'aria secca: sotto i -40 gradi la scia si forma. */
	inline bool ContrailForms(double AirTemperatureC) { return AirTemperatureC < -40.0; }
}
