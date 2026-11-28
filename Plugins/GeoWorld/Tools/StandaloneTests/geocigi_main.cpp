// =============================================================================
//  Test di CIGI 3.3 (Cigi/CigiPackets.h, Cigi/CigiTranslator.h), senza Unreal.
//
//  Uso: geocigi_tests [cigi_host_frame.bin]
//  Con il file (lo scrive il generatore Python, geoworld cigi-fixture) si
//  controlla anche che due scritture indipendenti dei pacchetti diano gli
//  STESSI byte, in big-endian.
// =============================================================================
#include "Cigi/CigiPackets.h"
#include "Cigi/CigiTranslator.h"
#include "Entities/EntityRegistry.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace GeoWorld;
using namespace GeoWorld::Cigi;
using GeoWorld::Core::FEcef;
using GeoWorld::Core::FGeodetic;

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

static bool Near(double A, double B, double Tolerance) { return std::fabs(A - B) <= Tolerance; }

static FIgControl Operate(uint32_t Frame, uint32_t Stamp = 0, bool bStamp = false, bool bExtrapolate = false)
{
	FIgControl G;
	G.Mode = 1;
	G.HostFrame = Frame;
	G.Timestamp = Stamp;
	G.bTimestampValid = bStamp;
	G.bExtrapolation = bExtrapolate;
	return G;
}

static FEntityControl Entity(uint16_t Id, double Lat, double Lon, double Alt, float Yaw = 0.0f)
{
	FEntityControl E;
	E.Entity = Id;
	E.Type = 12;
	E.Lat = Lat;
	E.Lon = Lon;
	E.Alt = Alt;
	E.Yaw = Yaw;
	return E;
}

static FMessage Parse(const std::vector<uint8_t>& Bytes)
{
	FMessage M;
	std::string Error;
	if (!ParseMessage(Bytes.data(), Bytes.size(), M, Error)) { std::printf("    (errore di lettura: %s)\n", Error.c_str()); }
	return M;
}

// =============================================================================
//  I pacchetti
// =============================================================================

static void TestPackets()
{
	Section("I pacchetti: misure, ordine dei byte, andata e ritorno");
	std::vector<uint8_t> Le, Be;
	WriteIgControl(Le, Operate(77, 123456, true, true));
	WriteIgControl(Be, Operate(77, 123456, true, true), true);
	Check(Le.size() == 24 && Le[0] == 1 && Le[1] == 24 && Le[2] == 3 && Le[6] == 0x00 && Le[7] == 0x80, "IG Control: 24 byte, versione 3, il numero magico little-endian e' 00 80");
	Check(Be[6] == 0x80 && Be[7] == 0x00 && Be[8] == 0 && Be[11] == 77 && Le[8] == 77, "big-endian: 80 00, e il frame dell'host scritto dal byte piu' alto");

	FEntityControl E = Entity(513, 45.0, 9.25, 1234.5, 271.0f);
	E.State = 1; E.bAttached = false; E.bCollision = true; E.Clamp = 2; E.bExtrapolation = true; E.Alpha = 200; E.Parent = 9;
	E.Roll = -3.5f; E.Pitch = 7.25f;
	WriteEntityControl(Le, E);
	WriteEntityControl(Be, E, true);
	Check(Le.size() == 24 + 48 && Le[24] == 2 && Le[25] == 48, "Entity Control: 48 byte");
	// 45.0 in IEEE 754 doppio e' 0x4046800000000000: in big-endian dal byte 24 del pacchetto.
	const uint8_t Lat45[8] = { 0x40, 0x46, 0x80, 0, 0, 0, 0, 0 };
	bool bLatBytes = true;
	for (int I = 0; I < 8; ++I) { bLatBytes = bLatBytes && Be[24 + 24 + static_cast<size_t>(I)] == Lat45[I] && Le[24 + 24 + 7 - static_cast<size_t>(I)] == Lat45[I]; }
	Check(bLatBytes, "la latitudine 45 ha i byte di IEEE 754 (40 46 80 00 ...) all'offset 24, nei due ordini");
	Check(Le[24 + 2] == 0x01 && Le[24 + 3] == 0x02 && Be[24 + 2] == 0x02 && Be[24 + 3] == 0x01, "l'id 513 = 0x0201, nei due ordini");
	// Il byte dei bit: stato 1 (bit 0-1), collisione (bit 3), aggancio al suolo 2 (bit 5-6) -> 0b0100'1001.
	Check(Le[24 + 4] == 0x49 && Le[24 + 5] == 0x20, "i bit del byte 4 (stato, collisione, clamp) e del byte 5 (estrapolazione, bit 5)", Fmt("byte 4 = %.0f, byte 5 = %.0f", Le[28], Le[29]));

	const FMessage ML = Parse(Le), MB = Parse(Be);
	Check(!ML.bBigEndian && MB.bBigEndian && ML.bHasIgControl && MB.bHasIgControl, "l'ordine dei byte si riconosce dal numero magico");
	const bool bSame = ML.Entities.size() == 1 && MB.Entities.size() == 1 && ML.Entities[0].Entity == 513 && MB.Entities[0].Entity == 513
		&& MB.Entities[0].Lat == 45.0 && MB.Entities[0].Lon == 9.25 && MB.Entities[0].Alt == 1234.5 && MB.Entities[0].Yaw == 271.0f
		&& MB.Entities[0].Roll == -3.5f && MB.Entities[0].Pitch == 7.25f && MB.Entities[0].Clamp == 2 && MB.Entities[0].bCollision
		&& MB.Entities[0].bExtrapolation && MB.Entities[0].Alpha == 200 && MB.Entities[0].Parent == 9 && MB.Entities[0].Type == 12
		&& ML.Entities[0].Lat == 45.0 && ML.Entities[0].Clamp == 2;
	Check(bSame, "Entity Control riletto uguale, nei due ordini");
	Check(MB.IgControl.HostFrame == 77 && MB.IgControl.Timestamp == 123456 && MB.IgControl.bTimestampValid && MB.IgControl.bExtrapolation
		&& MB.IgControl.Minor == 3 && MB.IgControl.Mode == 1, "IG Control riletto: frame, timestamp, i bit, la versione minore 3");

	// Tutti gli altri dell'host, in big-endian.
	std::vector<uint8_t> All;
	WriteIgControl(All, Operate(1), true);
	FComponentControl Cc; Cc.Component = 2; Cc.Instance = 513; Cc.Class = 0; Cc.State = 5; Cc.Data[0] = 0xDEADBEEF; Cc.Data[5] = 42;
	WriteComponentControl(All, Cc, false, true);
	WriteComponentControl(All, Cc, true, true);
	FArticulatedPart Ap; Ap.Entity = 513; Ap.Part = 3; Ap.bYaw = true; Ap.bZ = true; Ap.Yaw = 33.0f; Ap.Z = 0.5f;
	WriteArticulatedPart(All, Ap, true);
	FShortArticulatedPart Sp; Sp.Entity = 513; Sp.Part1 = 4; Sp.Part2 = 5; Sp.Dof1 = 5; Sp.Dof2 = 6; Sp.Value1 = 12.5f; Sp.Value2 = -4.0f; Sp.bEnabled2 = false;
	WriteShortArticulatedPart(All, Sp, true);
	FRateControl Rc; Rc.Entity = 513; Rc.Part = 3; Rc.bPart = true; Rc.bLocal = true; Rc.YawRate = 10.0f; Rc.XRate = 1.5f;
	WriteRateControl(All, Rc, true);
	FCelestialSphere Cs; Cs.Hour = 14; Cs.Minute = 30; Cs.bDateValid = true; Cs.Date = 6152025; Cs.StarIntensity = 80.0f; Cs.bMoon = false;
	WriteCelestialSphere(All, Cs, true);
	FAtmosphere At; At.Visibility = 8000.0f; At.WindSpeed = 5.0f; At.WindDirection = 270.0f; At.Humidity = 70; At.bModel = true;
	WriteAtmosphere(All, At, true);
	FWeatherControl Wc; Wc.Layer = 1; Wc.bEnabled = true; Wc.Coverage = 60.0f; Wc.Base = 1500.0f; Wc.Thickness = 800.0f; Wc.Severity = 3; Wc.CloudType = 7;
	Wc.bRandomLightning = true; Wc.Aerosol = 0.25f;
	WriteWeatherControl(All, Wc, true);
	FViewControl Vc; Vc.View = 2; Vc.Group = 0; Vc.Entity = 513; Vc.bX = true; Vc.bPitch = true; Vc.X = 5.0f; Vc.Pitch = -10.0f;
	WriteViewControl(All, Vc, true);
	FViewDefinition Vd; Vd.View = 2; Vd.Group = 1; Vd.bLeft = true; Vd.bRight = true; Vd.Left = -40.0f; Vd.Right = 40.0f; Vd.Projection = 1; Vd.ViewType = 3; Vd.Mirror = 2;
	WriteViewDefinition(All, Vd, true);
	FCollisionSegment Cg; Cg.Entity = 513; Cg.Segment = 7; Cg.bEnabled = true; Cg.Z2 = 10.0f; Cg.Mask = 3;
	WriteCollisionSegment(All, Cg, true);
	FHatHotRequest Hh; Hh.Id = 99; Hh.Type = 2; Hh.UpdatePeriod = 4; Hh.LatOrX = 45.5; Hh.LonOrY = 9.5; Hh.AltOrZ = 500.0;
	WriteHatHotRequest(All, Hh, true);
	FLosSegmentRequest Ls; Ls.Id = 5; Ls.bExtended = true; Ls.bDestinationEntityValid = true; Ls.DestinationEntity = 8; Ls.Source[0] = 45.0; Ls.Destination[2] = 300.0; Ls.UpdatePeriod = 2;
	WriteLosSegmentRequest(All, Ls, true);
	FLosVectorRequest Lv; Lv.Id = 6; Lv.bSourceEntity = true; Lv.SourceEntity = 513; Lv.Azimuth = 45.0f; Lv.Elevation = -5.0f; Lv.MaxRange = 2000.0f; Lv.Source[2] = 1.5;
	WriteLosVectorRequest(All, Lv, true);
	FConformalClamped Ccl; Ccl.Entity = 514; Ccl.Yaw = 15.0f; Ccl.Lat = 44.0; Ccl.Lon = 8.0;
	{
		// Conformal Clamped non ha una funzione di scrittura (l'host lo manda di rado): lo si scrive a mano, big-endian.
		FWriter W(All, true);
		const size_t P = W.Begin(Op::ConformalClampedEntity, Size::ConformalClampedEntity);
		W.U16(P + 2, Ccl.Entity); W.F32(P + 4, Ccl.Yaw); W.F64(P + 8, Ccl.Lat); W.F64(P + 16, Ccl.Lon);
	}
	const size_t Expected = 24 + 32 + 16 + 32 + 16 + 32 + 16 + 32 + 56 + 32 + 32 + 40 + 32 + 64 + 56 + 24;
	Check(All.size() == Expected, "le misure: ogni pacchetto e' lungo come dice la ICD", Fmt("%.0f byte su %.0f", static_cast<double>(All.size()), static_cast<double>(Expected)));
	const FMessage A = Parse(All);
	Check(A.Components.size() == 2 && A.Components[0].Data[0] == 0xDEADBEEF && A.Components[0].Data[5] == 42 && A.Components[1].Data[0] == 0xDEADBEEF
		&& A.Components[1].Data[5] == 0 && A.Components[0].State == 5 && A.Components[0].Instance == 513, "Component Control lungo e corto");
	Check(A.Parts.size() == 1 && A.Parts[0].bYaw && A.Parts[0].bZ && !A.Parts[0].bX && A.Parts[0].Yaw == 33.0f && A.Parts[0].Z == 0.5f && A.Parts[0].Part == 3,
		"Articulated Part: gli assi accesi e i valori");
	Check(A.ShortParts.size() == 1 && A.ShortParts[0].Dof1 == 5 && A.ShortParts[0].Dof2 == 6 && A.ShortParts[0].bEnabled1 && !A.ShortParts[0].bEnabled2
		&& A.ShortParts[0].Value2 == -4.0f, "Short Articulated Part: i due DOF a 3 bit e i due bit di abilitazione");
	Check(A.Rates.size() == 1 && A.Rates[0].bPart && A.Rates[0].bLocal && A.Rates[0].YawRate == 10.0f && A.Rates[0].XRate == 1.5f, "Rate Control (parte, assi locali)");
	Check(A.bHasCelestial && A.Celestial.Hour == 14 && A.Celestial.Minute == 30 && A.Celestial.Date == 6152025 && A.Celestial.bDateValid && !A.Celestial.bMoon
		&& A.Celestial.bSun, "Celestial Sphere");
	Check(A.bHasAtmosphere && A.Atmosphere.Visibility == 8000.0f && A.Atmosphere.WindDirection == 270.0f && A.Atmosphere.Humidity == 70 && A.Atmosphere.bModel, "Atmosphere Control");
	Check(A.Weather.size() == 1 && A.Weather[0].Coverage == 60.0f && A.Weather[0].Severity == 3 && A.Weather[0].CloudType == 7 && A.Weather[0].bRandomLightning
		&& A.Weather[0].Aerosol == 0.25f && A.Weather[0].Scope == 0, "Weather Control: i bit (tipo di nube 4 bit, gravita' 3 bit) e l'ultimo campo");
	Check(A.Views.size() == 1 && A.Views[0].bX && A.Views[0].bPitch && !A.Views[0].bYaw && A.Views[0].Pitch == -10.0f && A.Views[0].Entity == 513, "View Control");
	Check(A.ViewDefinitions.size() == 1 && A.ViewDefinitions[0].Group == 1 && A.ViewDefinitions[0].Left == -40.0f && A.ViewDefinitions[0].Projection == 1
		&& A.ViewDefinitions[0].ViewType == 3 && A.ViewDefinitions[0].Mirror == 2 && !A.ViewDefinitions[0].bNear, "View Definition");
	Check(A.Segments.size() == 1 && A.Segments[0].Z2 == 10.0f && A.Segments[0].Mask == 3 && A.Segments[0].Segment == 7, "Collision Segment Definition");
	Check(A.HatHot.size() == 1 && A.HatHot[0].Type == 2 && A.HatHot[0].UpdatePeriod == 4 && A.HatHot[0].AltOrZ == 500.0, "HAT/HOT Request");
	Check(A.LosSegments.size() == 1 && A.LosSegments[0].bExtended && A.LosSegments[0].bDestinationEntityValid && A.LosSegments[0].DestinationEntity == 8
		&& A.LosSegments[0].Destination[2] == 300.0 && A.LosSegments[0].UpdatePeriod == 2, "LOS Segment Request (l'ultimo campo al byte 62)");
	Check(A.LosVectors.size() == 1 && A.LosVectors[0].bSourceEntity && A.LosVectors[0].Azimuth == 45.0f && A.LosVectors[0].MaxRange == 2000.0f
		&& A.LosVectors[0].Source[2] == 1.5, "LOS Vector Request");
	Check(A.Conformal.size() == 1 && A.Conformal[0].Lat == 44.0 && A.Conformal[0].Yaw == 15.0f, "Conformal Clamped Entity");

	Section("I pacchetti dell'IG all'host");
	std::vector<uint8_t> Ig;
	FStartOfFrame Sof; Sof.IgFrame = 1000; Sof.LastHostFrame = 77; Sof.Timestamp = 55; Sof.bTimestampValid = true; Sof.Database = -3;
	WriteStartOfFrame(Ig, Sof);
	FHatHotResponse Hr; Hr.Id = 99; Hr.bValid = true; Hr.Type = 1; Hr.HostFrameLsn = 13; Hr.Height = 160.25;
	WriteHatHotResponse(Ig, Hr);
	FHatHotResponse He; He.bExtended = true; He.Id = 100; He.bValid = true; He.Hat = 1000.0; He.Hot = 160.0; He.NormalElevation = 89.5f; He.Material = 4;
	WriteHatHotResponse(Ig, He);
	FLosResponse Lr; Lr.Id = 5; Lr.bValid = true; Lr.bVisible = true; Lr.Count = 1; Lr.Range = 0.0;
	WriteLosResponse(Ig, Lr);
	FLosResponse Lx; Lx.bExtended = true; Lx.Id = 6; Lx.bValid = true; Lx.bEntityValid = true; Lx.bRangeValid = true; Lx.Entity = 513; Lx.Range = 812.5;
	Lx.Point[0] = 45.1; Lx.Point[2] = 160.0; Lx.Rgba[3] = 255; Lx.NormalAzimuth = 12.0f;
	WriteLosResponse(Ig, Lx);
	FCollisionNotification Cn; Cn.Entity = 513; Cn.Segment = 7; Cn.bEntity = true; Cn.Contacted = 8; Cn.Distance = 4.5f;
	WriteCollisionNotification(Ig, Cn);
	Check(Ig.size() == 24u + 16u + 40u + 16u + 56u + 16u && Ig[0] == 101 && Ig[6] == 0x00 && Ig[7] == 0x80, "Start of Frame per primo, con il numero magico; le misure giuste");
	const FMessage I = Parse(Ig);
	Check(I.bHasStartOfFrame && I.StartOfFrame.IgFrame == 1000 && I.StartOfFrame.LastHostFrame == 77 && I.StartOfFrame.Database == -3 && I.StartOfFrame.bTimestampValid,
		"Start of Frame riletto (il database negativo: sta caricando)");
	Check(I.HatHotResponses.size() == 2 && !I.HatHotResponses[0].bExtended && I.HatHotResponses[0].Type == 1 && I.HatHotResponses[0].HostFrameLsn == 13
		&& I.HatHotResponses[0].Height == 160.25 && I.HatHotResponses[1].bExtended && I.HatHotResponses[1].Hat == 1000.0 && I.HatHotResponses[1].Material == 4
		&& I.HatHotResponses[1].NormalElevation == 89.5f, "HAT/HOT Response semplice ed estesa");
	Check(I.LosResponses.size() == 2 && I.LosResponses[0].bVisible && !I.LosResponses[1].bVisible && I.LosResponses[1].bRangeValid && I.LosResponses[1].Entity == 513
		&& I.LosResponses[1].Range == 812.5 && I.LosResponses[1].Point[0] == 45.1 && I.LosResponses[1].Rgba[3] == 255, "LOS Response semplice ed estesa (bit 'visibile' in due posti diversi)");
	Check(I.Collisions.size() == 1 && I.Collisions[0].bEntity && I.Collisions[0].Contacted == 8 && I.Collisions[0].Distance == 4.5f, "Collision Segment Notification");

	Section("Messaggi rotti e pacchetti sconosciuti");
	std::vector<uint8_t> Odd;
	WriteIgControl(Odd, Operate(3));
	const size_t Strange = Odd.size();
	Odd.resize(Strange + 12, 0);
	Odd[Strange] = 200; Odd[Strange + 1] = 12;
	WriteEntityControl(Odd, Entity(4, 1, 2, 3));
	const FMessage O = Parse(Odd);
	Check(O.Unknown == 1 && O.Entities.size() == 1 && O.Entities[0].Entity == 4, "un pacchetto sconosciuto si salta con la sua lunghezza, il successivo si legge");
	FMessage Bad;
	std::string Error;
	std::vector<uint8_t> Broken = Odd;
	Broken[6] = 0x12;
	const bool bMagic = ParseMessage(Broken.data(), Broken.size(), Bad, Error);
	const std::string MagicError = Error;
	Broken = Odd; Broken[2] = 2;
	const bool bVersion = ParseMessage(Broken.data(), Broken.size(), Bad, Error);
	const std::string VersionError = Error;
	Broken = Odd; Broken[Strange + 1] = 0;
	const bool bZero = ParseMessage(Broken.data(), Broken.size(), Bad, Error);
	Broken = Odd; Broken.resize(Broken.size() - 5);
	const bool bOverflow = ParseMessage(Broken.data(), Broken.size(), Bad, Error);
	const bool bShort = ParseMessage(Odd.data(), 5, Bad, Error);
	Broken = Odd; Broken[0] = 2;
	const bool bFirst = ParseMessage(Broken.data(), Broken.size(), Bad, Error);
	Check(!bMagic && !bVersion && !bZero && !bOverflow && !bShort && !bFirst, "rifiutati: numero magico, versione 2, lunghezza zero, pacchetto che esce, messaggio corto, primo pacchetto sbagliato",
		MagicError + " / " + VersionError);
}

// =============================================================================
//  Il traduttore: le entita'
// =============================================================================

static std::vector<uint8_t> Message(const FIgControl& G, const std::vector<FEntityControl>& Entities = {})
{
	std::vector<uint8_t> Bytes;
	WriteIgControl(Bytes, G);
	for (const FEntityControl& E : Entities) { WriteEntityControl(Bytes, E); }
	return Bytes;
}

static const FEntityUpdate* UpdateFor(const FTranslator::FOutput& Out, uint16_t Id, bool bRemove = false)
{
	for (const FEntityUpdate& U : Out.Updates) { if (U.Key.Native == Id && U.bRemove == bRemove) { return &U; } }
	return nullptr;
}

static void TestEntities()
{
	Section("Il traduttore: entita', tempo, moto");
	FTranslator::FSettings Settings;
	Settings.SourceId = 7;
	FTranslator T(Settings);
	FTranslator::FOutput Out;

	T.Process(Parse(Message(Operate(1), { Entity(3, 45.0, 9.0, 100.0, 90.0f) })), 10.0, Out);
	const FEntityUpdate* U = UpdateFor(Out, 3);
	const FGeodetic G = Core::EcefToGeodetic(U ? U->State.Position : FEcef{}, Core::WGS84);
	Check(U && U->bHasState && U->Key.Source == 7 && U->ModelId == 12 && U->bAboveSeaLevel && U->Label == "CIGI 3"
		&& Near(G.LatDeg(), 45.0, 1e-9) && Near(G.LonDeg(), 9.0, 1e-9) && Near(G.HeightM, 100.0, 1e-6),
		"Entity Control -> un'entita': la chiave (sorgente, id), il modello = il tipo, la quota sul MARE", Fmt("%.6f %.6f %.3f", G.LatDeg(), G.LonDeg(), G.HeightM));
	const Entities::FEuler Angles = Entities::LocalEulerFromOrientation(G.LatRad, G.LonRad, U ? U->State.Orientation : Entities::FQuatD{});
	const FEcef Nose = Entities::EcefToNed(G.LatRad, G.LonRad, U ? U->State.Orientation.Rotate(FEcef{ 1, 0, 0 }) : FEcef{});
	Check(Near(Angles.Yaw, Core::DegToRad * 90.0, 1e-9) && Near(Nose.Y, 1.0, 1e-9), "imbardata 90: il muso verso EST (l'asse x del corpo nel NED e' (0, 1, 0))");
	Check(U && U->Algorithm == Entities::EDeadReckoning::Static, "senza estrapolazione: dove dice l'host (fermo)");

	// Il registro con il geoide alza la quota.
	Entities::FEntityRegistry Registry;
	Registry.GeoidUndulation = [](const FGeodetic&) { return 50.0; };
	if (U) { Registry.Apply(*U); }
	const Entities::FEntityRecord* Record = Registry.Find(T.KeyOf(3));
	const FGeodetic Drawn = Core::EcefToGeodetic(Record ? Registry.PoseAt(*Record, 10.0).Position : FEcef{}, Core::WGS84);
	Check(Record && Near(Drawn.HeightM, 150.0, 1e-3), "nel registro: 100 m sul mare + 50 di geoide = 150 m sull'ellissoide", Fmt("%.3f", Drawn.HeightM));

	// L'estrapolazione per differenze: due messaggi a 0,1 s (timestamp), 10 m piu' a nord.
	FTranslator D(Settings);
	FEntityControl E1 = Entity(5, 45.0, 9.0, 1000.0);
	E1.bExtrapolation = true;
	D.Process(Parse(Message(Operate(1, 100000, true, true), { E1 })), 1.0, Out);
	const double MetresPerDegree = 111131.745;   // a 45 gradi, circa
	FEntityControl E2 = E1;
	E2.Lat = 45.0 + 10.0 / MetresPerDegree;
	D.Process(Parse(Message(Operate(2, 110000, true, true), { E2 })), 1.1, Out);
	U = UpdateFor(Out, 5);
	const FEcef VelocityNed = Entities::EcefToNed(45.0 * Core::DegToRad, 9.0 * Core::DegToRad, U ? U->State.Velocity : FEcef{});
	Check(U && U->Algorithm == Entities::EDeadReckoning::FPW && Near(VelocityNed.X, 100.0, 0.5) && Near(U->State.Time, 1.1, 1e-9),
		"estrapolazione accesa: 10 m in 0,1 s -> 100 m/s a nord, algoritmo FPW, il tempo dal timestamp", Fmt("%.2f m/s nord, t %.3f", VelocityNed.X, U ? U->State.Time : 0.0));
	D.Process(Parse(Message(Operate(3, 115000, true, true))), 1.15, Out);
	const bool bStillMoving = UpdateFor(Out, 5) == nullptr || UpdateFor(Out, 5)->bHasState == false;
	D.Process(Parse(Message(Operate(4, 125000, true, true))), 1.25, Out);
	U = UpdateFor(Out, 5);
	Check(bStillMoving && U && U->bHasState && U->Algorithm == Entities::EDeadReckoning::Static && U->State.Velocity.Length() == 0.0,
		"l'host tace su di lei: per 0,05 s continua, oltre 0,1 s si ferma dove l'aveva messa (CIGI: chi non riceve comandi sta fermo)");
	FTranslator Nx(Settings);
	FEntityControl N1 = E1;
	N1.bExtrapolation = false;
	Nx.Process(Parse(Message(Operate(1, 100000, true, true), { N1 })), 1.0, Out);
	FEntityControl N2 = N1;
	N2.Lat = E2.Lat;
	Nx.Process(Parse(Message(Operate(2, 110000, true, true), { N2 })), 1.1, Out);
	U = UpdateFor(Out, 5);
	Check(U && U->Algorithm == Entities::EDeadReckoning::Static, "estrapolazione permessa da IG Control ma non dall'entita': ferma");

	// Il timestamp gira a 2^32.
	FTranslator W(Settings);
	W.Process(Parse(Message(Operate(1, 0xFFFFFF00u, true))), 0.0, Out);
	const double Before = Out.SimSeconds;
	W.Process(Parse(Message(Operate(2, 0x00000100u, true))), 0.0, Out);
	Check(Near(Out.SimSeconds - Before, 512.0 * TimestampTick, 1e-9), "il timestamp che ricomincia da zero (ogni 11,9 ore): il tempo va avanti lo stesso",
		Fmt("+%.6f s", Out.SimSeconds - Before));

	Section("Il traduttore: Rate Control");
	FTranslator R(Settings);
	std::vector<uint8_t> Bytes = Message(Operate(1, 0, true), { Entity(8, 45.0, 9.0, 500.0, 0.0f) });
	FRateControl Rc; Rc.Entity = 8; Rc.XRate = 50.0f; Rc.YawRate = 10.0f;
	WriteRateControl(Bytes, Rc);
	R.Process(Parse(Bytes), 0.0, Out);
	U = UpdateFor(Out, 8);
	FEcef Ned = Entities::EcefToNed(45.0 * Core::DegToRad, 9.0 * Core::DegToRad, U ? U->State.Velocity : FEcef{});
	Check(U && U->Algorithm == Entities::EDeadReckoning::RPW && Near(Ned.X, 50.0, 1e-6) && Near(U->State.AngularVelocity.Z, 10.0 * Core::DegToRad, 1e-9),
		"rate nel mondo: 50 m/s a nord e 10 gradi/s di imbardata -> velocita' e rotazione, algoritmo RPW (l'IG la muove da solo)");
	// Le rate cambiano senza un nuovo Entity Control: la posizione e' andata avanti di 1 s a 50 m/s.
	Bytes.clear();
	WriteIgControl(Bytes, Operate(2, 100000, true));
	FRateControl Local = Rc; Local.bLocal = true; Local.YawRate = 0.0f; Local.XRate = 20.0f;
	WriteRateControl(Bytes, Local);
	R.Process(Parse(Bytes), 1.0, Out);
	U = UpdateFor(Out, 8);
	const FGeodetic Moved = Core::EcefToGeodetic(U ? U->State.Position : FEcef{}, Core::WGS84);
	const double North = (Moved.LatDeg() - 45.0) * MetresPerDegree;
	const FEcef Body = U ? U->State.Orientation.Conjugate().Rotate(U->State.Velocity) : FEcef{};
	Check(U && U->bHasState && Near(North, 50.0, 0.5) && Near(Body.X, 20.0, 1e-6) && U->Algorithm == Entities::EDeadReckoning::FPW,
		"rate nuove (assi dell'entita') senza Entity Control: si riparte da dove era arrivata (50 m piu' a nord), 20 m/s in avanti",
		Fmt("%.2f m a nord, %.2f m/s avanti", North, Body.X));

	Section("Il traduttore: aggancio, distruzione, entita' inattive");
	FTranslator A(Settings);
	FEntityControl Child = Entity(4, 2.0, 0.0, -1.0, 30.0f);
	Child.bAttached = true;
	Child.Parent = 3;
	A.Process(Parse(Message(Operate(1), { Entity(3, 45.0, 9.0, 100.0, 90.0f), Child })), 0.0, Out);
	const FEntityUpdate* C = UpdateFor(Out, 4);
	Check(C && C->bHasAttach && C->Attach.bAttached && C->Attach.Parent == A.KeyOf(3) && C->Attach.Offset.X == 2.0 && C->Attach.Offset.Z == -1.0
		&& Near(C->Attach.Relative.Yaw, 30.0 * Core::DegToRad, 1e-9) && !C->bAboveSeaLevel && !C->bClampToGround,
		"agganciata: la madre, lo spostamento (avanti 2, su 1) e l'imbardata relativa");
	Entities::FEntityRegistry Reg;
	for (const FEntityUpdate& Each : Out.Updates) { Reg.Apply(Each); }
	const Entities::FEntityRecord* Parent = Reg.Find(A.KeyOf(3));
	const Entities::FEntityRecord* Kid = Reg.Find(A.KeyOf(4));
	if (Parent && Kid)
	{
		const Entities::FDrawnPose Pp = Reg.PoseAt(*Parent, 0.0), Pk = Reg.PoseAt(*Kid, 0.0);
		const FEcef Offset = Entities::EcefToNed(45.0 * Core::DegToRad, 9.0 * Core::DegToRad, Pk.Position - Pp.Position);
		Check(Near(Offset.Y, 2.0, 1e-6) && Near(Offset.Z, -1.0, 1e-6), "nel registro la figlia sta 2 m davanti alla madre (che guarda a est) e 1 m sopra",
			Fmt("NED %.3f %.3f %.3f", Offset.X, Offset.Y, Offset.Z));
	}
	else
	{
		Check(false, "nel registro la figlia sta 2 m davanti alla madre");
	}
	FEntityControl Dead = Entity(3, 45.0, 9.0, 100.0);
	Dead.State = 2;
	A.Process(Parse(Message(Operate(2), { Dead })), 0.1, Out);
	Check(UpdateFor(Out, 3, true) && UpdateFor(Out, 4, true) && A.ActiveEntities() == 0, "la madre distrutta: se ne vanno lei e la figlia");

	FTranslator Hide(Settings);
	Hide.Process(Parse(Message(Operate(1), { Entity(3, 45.0, 9.0, 100.0), Child })), 0.0, Out);
	FEntityControl Sleeping = Entity(3, 45.0, 9.0, 100.0);
	Sleeping.State = 0;
	Hide.Process(Parse(Message(Operate(2), { Sleeping })), 0.1, Out);
	Check(UpdateFor(Out, 3, true) && !UpdateFor(Out, 4, true) && Hide.ActiveEntities() == 1, "la madre solo inattiva: si nasconde lei, la figlia resta (non e' distrutta)");

	FTranslator In(Settings);
	Bytes = Message(Operate(1), { Entity(9, 45.0, 9.0, 0.0) });
	FArticulatedPart Turret; Turret.Entity = 9; Turret.Part = 1; Turret.bYaw = true; Turret.Yaw = 40.0f;
	WriteArticulatedPart(Bytes, Turret);
	In.Process(Parse(Bytes), 0.0, Out);
	FEntityControl Off = Entity(9, 45.0, 9.0, 0.0);
	Off.State = 0;
	In.Process(Parse(Message(Operate(2), { Off })), 0.1, Out);
	const bool bHidden = UpdateFor(Out, 9, true) != nullptr && In.ActiveEntities() == 0;
	In.Process(Parse(Message(Operate(3), { Entity(9, 45.0, 9.0, 0.0) })), 0.2, Out);
	U = UpdateFor(Out, 9);
	Check(bHidden && U && U->bHasState && U->Articulations.size() == 1 && U->Articulations[0].Value == 40.0,
		"inattiva: tolta dal registro; riattivata: rinasce con la torretta dov'era");

	Section("Il traduttore: articolazioni");
	FTranslator P(Settings);
	Bytes.clear();
	WriteIgControl(Bytes, Operate(1, 0, true));
	WriteEntityControl(Bytes, Entity(9, 45.0, 9.0, 0.0));
	FArticulatedPart Gun; Gun.Entity = 9; Gun.Part = 1; Gun.bYaw = true; Gun.bZ = true; Gun.Yaw = 30.0f; Gun.Z = 0.5f;
	WriteArticulatedPart(Bytes, Gun);
	FShortArticulatedPart Short; Short.Entity = 9; Short.Part1 = 2; Short.Dof1 = 5; Short.Value1 = 10.0f; Short.Dof2 = 0;
	WriteShortArticulatedPart(Bytes, Short);
	FRateControl Spin; Spin.Entity = 9; Spin.Part = 1; Spin.bPart = true; Spin.YawRate = 10.0f;
	WriteRateControl(Bytes, Spin);
	P.Process(Parse(Bytes), 0.0, Out);
	U = UpdateFor(Out, 9);
	double Yaw = -1, Z = -1, Pitch = -1;
	bool bAllCigi = true;
	for (const Models::FArticulationValue& V : U ? U->Articulations : std::vector<Models::FArticulationValue>{})
	{
		bAllCigi = bAllCigi && V.Source == Models::EArticulationSource::Cigi && !V.bRate;
		if (V.Id == 1 && V.Motion == Models::EMotion::Yaw) { Yaw = V.Value; }
		if (V.Id == 1 && V.Motion == Models::EMotion::Z) { Z = V.Value; }
		if (V.Id == 2 && V.Motion == Models::EMotion::Pitch) { Pitch = V.Value; }
	}
	Check(U && bAllCigi && Yaw == 30.0 && Z == -0.5 && Pitch == 10.0, "parte 1: imbardata 30, z 0,5 in GIU' -> -0,5 (il nostro z e' in su); parte 2 (corto): beccheggio 10",
		Fmt("yaw %.1f z %.2f pitch %.1f", Yaw, Z, Pitch));
	P.Process(Parse(Message(Operate(2, 50000, true))), 0.5, Out);
	U = UpdateFor(Out, 9);
	Yaw = -1;
	for (const Models::FArticulationValue& V : U ? U->Articulations : std::vector<Models::FArticulationValue>{})
	{
		if (V.Id == 1 && V.Motion == Models::EMotion::Yaw) { Yaw = V.Value; }
	}
	Check(U && !U->bHasState && Near(Yaw, 35.0, 1e-9), "la parte con la rate di 10 gradi/s: dopo 0,5 s e' a 35 (la integra il traduttore)", Fmt("%.3f", Yaw));

	Section("Il traduttore: componenti -> aspetto");
	FTranslator K(Settings);
	Bytes = Message(Operate(1), { Entity(9, 45.0, 9.0, 0.0) });
	FComponentControl Damage; Damage.Class = ComponentClass::Entity; Damage.Instance = 9; Damage.Component = EntityComponent::Damage; Damage.State = 2;
	WriteComponentControl(Bytes, Damage);
	K.Process(Parse(Bytes), 0.0, Out);
	Entities::FEntityRegistry Looks;
	for (const FEntityUpdate& Each : Out.Updates) { Looks.Apply(Each); }
	const Entities::FEntityRecord* Look = Looks.Find(K.KeyOf(9));
	Check(Look && Look->Appearance.Damage == 2 && !Look->bAppearanceKnown, "il danno 2; le luci non dette: le accende ancora la notte");
	Bytes.clear();
	WriteIgControl(Bytes, Operate(2));
	FComponentControl Lights = Damage; Lights.Component = EntityComponent::Lights; Lights.State = 0x05;
	WriteComponentControl(Bytes, Lights, true);
	FComponentControl Unknown = Damage; Unknown.Class = ComponentClass::Sensor;
	WriteComponentControl(Bytes, Unknown);
	K.Process(Parse(Bytes), 0.1, Out);
	for (const FEntityUpdate& Each : Out.Updates) { Looks.Apply(Each); }
	Look = Looks.Find(K.KeyOf(9));
	Check(Look && Look->bAppearanceKnown && Look->Appearance.bNavLights && Look->Appearance.bLandingLights && !Look->Appearance.bAntiCollision
		&& Look->Appearance.Damage == 2, "le luci 0b101 (componente corto): navigazione e atterraggio; ora sono del protocollo, e il danno resta");
	Check(Out.Notes.size() == 1 && Out.Notes[0].find("classe 3") != std::string::npos, "un componente di un'altra classe: detto una volta", Out.Notes.empty() ? "" : Out.Notes[0]);
	K.Process(Parse(Bytes), 0.2, Out);
	Check(Out.Notes.empty(), "la seconda volta non si ripete");

	Section("Il traduttore: battito, standby, messaggi senza IG Control");
	FTranslator B(Settings);
	B.Process(Parse(Message(Operate(1), { Entity(9, 45.0, 9.0, 0.0) })), 0.0, Out);
	B.Process(Parse(Message(Operate(2))), 0.5, Out);
	const bool bQuiet = UpdateFor(Out, 9) == nullptr;
	B.Process(Parse(Message(Operate(3))), 1.05, Out);
	U = UpdateFor(Out, 9);
	Check(bQuiet && U && !U->bHasState && U->Articulations.empty(), "CIGI non ripete le entita': un battito vuoto ogni secondo le tiene vive nel registro");
	FIgControl Standby = Operate(4);
	Standby.Mode = 0;
	B.Process(Parse(Message(Standby, { Entity(10, 45.0, 9.0, 0.0) })), 1.1, Out);
	Check(Out.bReset && UpdateFor(Out, 9, true) && !UpdateFor(Out, 10) && B.ActiveEntities() == 0, "standby: tolte tutte, e gli Entity Control ignorati");
	std::vector<uint8_t> Headless;
	WriteStartOfFrame(Headless, FStartOfFrame{});
	B.Process(Parse(Headless), 1.2, Out);
	Check(!Out.bHasIgControl && Out.Updates.empty() && B.Stats().Ignored == 1, "un messaggio che non comincia con IG Control: scartato");
}

// =============================================================================
//  Il traduttore: ambiente, viste, domande
// =============================================================================

static void TestEnvironment()
{
	Section("Il traduttore: cielo, atmosfera, meteo");
	FTranslator T;
	FTranslator::FOutput Out;
	std::vector<uint8_t> Bytes;
	WriteIgControl(Bytes, Operate(1));
	FCelestialSphere Cs; Cs.Hour = 14; Cs.Minute = 30; Cs.bDateValid = true; Cs.Date = EncodeDate(2025, 6, 15); Cs.StarIntensity = 50.0f;
	WriteCelestialSphere(Bytes, Cs);
	FAtmosphere At; At.Visibility = 8000.0f; At.WindSpeed = 5.0f; At.WindDirection = 270.0f; At.AirTemperature = 22.0f;
	WriteAtmosphere(Bytes, At);
	FWeatherControl Low; Low.Layer = 1; Low.bEnabled = true; Low.Coverage = 60.0f; Low.Base = 1500.0f; Low.Thickness = 800.0f;
	FWeatherControl High = Low; High.Layer = 2; High.Coverage = 30.0f; High.Base = 6000.0f;
	FWeatherControl Off = Low; Off.Layer = 3; Off.Coverage = 100.0f; Off.bEnabled = false;
	FWeatherControl Rain; Rain.Layer = 4; Rain.bEnabled = true; Rain.Severity = 3; Rain.Coverage = 0.0f;
	FWeatherControl Fog; Fog.Layer = 0; Fog.bEnabled = true; Fog.Visibility = 300.0f; Fog.Base = 0.0f; Fog.Thickness = 80.0f;
	FWeatherControl Regional = Rain; Regional.Scope = 1; Regional.Severity = 5;
	for (const FWeatherControl& W : { Low, High, Off, Rain, Fog, Regional }) { WriteWeatherControl(Bytes, W); }
	T.Process(Parse(Bytes), 0.0, Out);
	const FSkyTime& Sky = T.SkyTime();
	Check(Out.bSkyTimeChanged && Sky.bValid && Sky.bDateValid && Sky.Year == 2025 && Sky.Month == 6 && Sky.Day == 15 && Near(Sky.Hour, 14.5, 1e-12)
		&& Near(Sky.StarIntensity, 0.5, 1e-9), "Celestial Sphere: 15/06/2025 alle 14:30 (la data MMDDYYYY), stelle al 50%");
	Check(Out.bAtmosphereChanged && T.Atmosphere().VisibilityM == 8000.0 && T.Atmosphere().WindFromDeg == 270.0 && T.Atmosphere().TemperatureC == 22.0,
		"Atmosphere: visibilita' 8 km, vento da ovest, 22 gradi");
	const FWeatherState& W = T.Weather();
	Check(Out.bWeatherChanged && W.bClouds && Near(W.CloudCover, 0.6, 1e-6) && W.CloudBaseM == 1500.0 && W.CloudThicknessM == 800.0,
		"le nuvole: dello strato acceso che copre di piu' (il 60% a 1500 m; lo strato spento al 100% non conta)");
	Check(W.PrecipitationLayer == WeatherLayer::Rain && W.PrecipitationRateMmH == 10.0 && W.PrecipitationCoverage == 1.0,
		"la pioggia di gravita' 3: 10 mm/h, dappertutto (copertura non detta); la regionale di gravita' 5 non conta");
	Check(W.bGroundFog && W.FogVisibilityM == 300.0 && W.FogTopM == 80.0, "la nebbia al suolo: 300 m di visibilita', fino a 80 m");
	Check(!Out.Notes.empty(), "il meteo regionale: detto che e' ignorato", Out.Notes.empty() ? "" : Out.Notes.back());
	T.Process(Parse(Bytes), 0.016, Out);
	Check(!Out.bSkyTimeChanged && !Out.bAtmosphereChanged && !Out.bWeatherChanged, "lo stesso ambiente al frame dopo: nessun cambiamento (gli host lo rimandano sempre)");
	Check(PrecipitationRateForSeverity(0) == 1.0 && PrecipitationRateForSeverity(5) == 50.0 && PrecipitationRateForSeverity(9) == 50.0, "la tabella della gravita', anche fuori scala");
	int Y = 0, M = 0, D = 0;
	Check(DecodeDate(12312024u, Y, M, D) && Y == 2024 && M == 12 && D == 31 && !DecodeDate(13012024u, Y, M, D), "le date: 12312024 e' il 31/12/2024; il mese 13 no");

	Section("Il traduttore: viste e segmenti");
	Bytes.clear();
	WriteIgControl(Bytes, Operate(2));
	FViewDefinition Vd; Vd.View = 0; Vd.Group = 1; Vd.bLeft = true; Vd.bRight = true; Vd.bTop = true; Vd.bBottom = true;
	Vd.Left = -40.0f; Vd.Right = 40.0f; Vd.Top = 25.0f; Vd.Bottom = -25.0f;
	WriteViewDefinition(Bytes, Vd);
	FViewDefinition Vd2 = Vd; Vd2.View = 1;
	WriteViewDefinition(Bytes, Vd2);
	FViewControl Vc; Vc.View = 0; Vc.Entity = 3; Vc.bX = true; Vc.bPitch = true; Vc.X = 5.0f; Vc.Y = 99.0f; Vc.Pitch = -10.0f;
	WriteViewControl(Bytes, Vc);
	FViewControl Group; Group.Group = 1; Group.Entity = 4; Group.bYaw = true; Group.Yaw = 45.0f;
	WriteViewControl(Bytes, Group);
	FCollisionSegment Seg; Seg.Entity = 3; Seg.Segment = 1; Seg.bEnabled = true; Seg.Z2 = 10.0f;
	WriteCollisionSegment(Bytes, Seg);
	T.Process(Parse(Bytes), 0.1, Out);
	const auto& Views = T.Views();
	const auto V0 = Views.find(0), V1 = Views.find(1);
	Check(Out.bViewsChanged && V0 != Views.end() && V0->second.bDefined && V0->second.HorizontalFov() == 80.0 && V0->second.VerticalFov() == 50.0,
		"View Definition: 80 x 50 gradi");
	Check(V0 != Views.end() && V0->second.Offset[0] == 5.0 && V0->second.Offset[1] == 0.0 && V0->second.Pitch == -10.0,
		"View Control: solo i campi accesi (x 5, beccheggio -10; la y 99 non accesa resta 0)");
	Check(V0 != Views.end() && V1 != Views.end() && V0->second.Entity == 4 && V1->second.Entity == 4 && V0->second.Yaw == 45.0 && V1->second.Yaw == 45.0,
		"View Control di gruppo: tutte le viste del gruppo 1 sull'entita' 4, imbardata 45");
	Check(T.Segments().size() == 1 && T.Segments().begin()->first == 3u * 256u + 1u, "il segmento di collisione ricordato");
	Bytes.clear();
	WriteIgControl(Bytes, Operate(3));
	Seg.bEnabled = false;
	WriteCollisionSegment(Bytes, Seg);
	T.Process(Parse(Bytes), 0.2, Out);
	Check(T.Segments().empty(), "spento: dimenticato");

	Section("Il traduttore: domande una volta e periodiche");
	FTranslator Q;
	Bytes.clear();
	WriteIgControl(Bytes, Operate(1));
	FHatHotRequest Once; Once.Id = 1;
	FHatHotRequest Every2; Every2.Id = 2; Every2.UpdatePeriod = 2;
	WriteHatHotRequest(Bytes, Once);
	WriteHatHotRequest(Bytes, Every2);
	FLosSegmentRequest Los; Los.Id = 3; Los.UpdatePeriod = 1;
	WriteLosSegmentRequest(Bytes, Los);
	Q.Process(Parse(Bytes), 0.0, Out);
	const size_t First = Out.HatHot.size() + Out.LosSegments.size();
	std::string Pattern;
	for (int Frame = 2; Frame <= 6; ++Frame)
	{
		Q.Process(Parse(Message(Operate(static_cast<uint32_t>(Frame)))), 0.1 * Frame, Out);
		Pattern += std::to_string(Out.HatHot.size()) + std::to_string(Out.LosSegments.size()) + " ";
	}
	Check(First == 3 && Pattern == "01 11 01 11 01 ", "al primo frame tutte e tre; poi la HAT/HOT ogni 2 frame, la linea di vista a ogni frame", Pattern);
	Bytes.clear();
	WriteIgControl(Bytes, Operate(7));
	Every2.UpdatePeriod = 0;
	WriteHatHotRequest(Bytes, Every2);
	Q.Process(Parse(Bytes), 0.7, Out);
	Q.Process(Parse(Message(Operate(8))), 0.8, Out);
	Q.Process(Parse(Message(Operate(9))), 0.9, Out);
	Check(Out.HatHot.empty() && Out.LosSegments.size() == 1, "la stessa domanda con periodo 0: risposta una volta, e la periodica finisce");
}

// =============================================================================
//  Le risposte, con un mondo finto
// =============================================================================

namespace
{
	/** Un mondo piatto: terreno a 200 m sull'ellissoide, geoide 40 m, un'entita' sferica (raggio 5 m). */
	struct FFakeWorld
	{
		FEcef EntityPosition;
		Entities::FQuatD EntityOrientation;
		uint16_t EntityId = 3;

		FWorld Make() const
		{
			FWorld W;
			W.Undulation = [](double, double) { return 40.0; };
			W.Ground = [](double, double, double& H) { H = 200.0; return true; };
			W.EntityPose = [this](uint16_t Id, FEcef& P, Entities::FQuatD& Q)
			{
				if (Id != EntityId) { return false; }
				P = EntityPosition;
				Q = EntityOrientation;
				return true;
			};
			const Entities::FGroundSampler Ground = W.Ground;
			W.Trace = [this, Ground](const FEcef& From, const FEcef& To, int32_t Ignore, FHit& Hit)
			{
				// La sfera dell'entita'.
				const FEcef D = To - From;
				const double Length = D.Length();
				const FEcef U = D * (1.0 / Length);
				double Best = 1.0e30;
				if (Ignore != EntityId)
				{
					const FEcef M = From - EntityPosition;
					const double B = M.Dot(U), C = M.Dot(M) - 25.0, Disc = B * B - C;
					if (Disc >= 0.0)
					{
						const double T = -B - std::sqrt(Disc);
						if (T >= 0.0 && T <= Length) { Best = T; Hit.bEntity = true; Hit.Entity = EntityId; Hit.Point = From + U * T; Hit.Normal = (Hit.Point - EntityPosition).Normalized(); }
					}
				}
				Entities::FTerrainHit Th;
				if (Entities::SegmentTerrain(From, To, Ground, 1.0, Th) && Th.DistanceM < Best)
				{
					Best = Th.DistanceM;
					Hit.bEntity = false;
					Hit.Point = Th.Point;
					Hit.Normal = Th.Normal;
				}
				return Best < 1.0e29;
			};
			return W;
		}
	};

	FEcef MslPoint(double Lat, double Lon, double AltMsl) { return Core::GeodeticToEcef(FGeodetic::FromDegrees(Lat, Lon, AltMsl + 40.0), Core::WGS84); }
}

static void TestAnswers()
{
	Section("Le risposte: HAT/HOT");
	FFakeWorld Fake;
	Fake.EntityPosition = MslPoint(45.0, 9.0, 1160.0);
	Fake.EntityOrientation = Entities::OrientationFromLocalEuler(45.0 * Core::DegToRad, 9.0 * Core::DegToRad, Entities::FEuler{});
	const FWorld World = Fake.Make();
	FHatHotRequest Q; Q.Id = 11; Q.Type = 2; Q.LatOrX = 45.0; Q.LonOrY = 9.0; Q.AltOrZ = 1160.0;
	const FHatHotResponse R = AnswerHatHot(Q, World, 0x1235);
	Check(R.bValid && R.bExtended && Near(R.Hot, 160.0, 1e-6) && Near(R.Hat, 1000.0, 1e-4) && R.HostFrameLsn == 5,
		"terreno a 200 m ellissoidici con 40 m di geoide: HOT 160 sul mare; a 1160 m sul mare HAT 1000; il frame dell'host (le 4 cifre basse)",
		Fmt("HOT %.4f HAT %.4f", R.Hot, R.Hat));
	Check(Near(R.NormalElevation, 90.0, 0.01), "la normale di un terreno piatto: elevazione 90 gradi", Fmt("%.4f", R.NormalElevation));
	Q.Type = 1;
	const FHatHotResponse Hot = AnswerHatHot(Q, World, 0);
	Q.Type = 0;
	const FHatHotResponse Hat = AnswerHatHot(Q, World, 0);
	Check(!Hot.bExtended && Hot.Type == 1 && Near(Hot.Height, 160.0, 1e-6) && Hat.Type == 0 && Near(Hat.Height, 1000.0, 1e-4), "le risposte semplici: HOT e HAT");
	FHatHotRequest Rel; Rel.Id = 12; Rel.Type = 0; Rel.bEntityCoordinates = true; Rel.Entity = 3; Rel.AltOrZ = 10.0;
	const FHatHotResponse RelR = AnswerHatHot(Rel, World, 0);
	Rel.Entity = 99;
	const FHatHotResponse Missing = AnswerHatHot(Rel, World, 0);
	Check(RelR.bValid && Near(RelR.Height, 990.0, 1e-3) && !Missing.bValid, "negli assi dell'entita': 10 m sotto di lei (z in giu') -> HAT 990; un'entita' che non c'e': non valida",
		Fmt("%.4f", RelR.Height));
	FWorld Empty = World;
	Empty.Ground = [](double, double, double&) { return false; };
	Check(!AnswerHatHot(Q, Empty, 0).bValid, "dove il terreno non c'e' (tile non caricata): non valida");

	Section("Le risposte: linee di vista");
	FLosSegmentRequest Ls; Ls.Id = 21; Ls.bExtended = true;
	Ls.Source[0] = 45.0; Ls.Source[1] = 9.01; Ls.Source[2] = 1160.0;
	Ls.Destination[0] = 45.01; Ls.Destination[1] = 9.01; Ls.Destination[2] = 1160.0;
	const FLosResponse Clear = AnswerLosSegment(Ls, World, 0);
	Check(Clear.bValid && Clear.bVisible && !Clear.bRangeValid, "in quota, lontano dall'entita': visibile");
	Ls.Destination[2] = 0.0;   // sotto il terreno (che e' a 160 sul mare)
	const FLosResponse Ground = AnswerLosSegment(Ls, World, 0);
	const double Full = (MslPoint(45.01, 9.01, 0.0) - MslPoint(45.0, 9.01, 1160.0)).Length();
	Check(Ground.bValid && !Ground.bVisible && Ground.bRangeValid && !Ground.bEntityValid && Ground.Range < Full && Near(Ground.Point[2], 160.0, 1.0),
		"verso un punto sotto terra: tagliata dal terreno, il punto del colpo a 160 m sul mare", Fmt("%.1f m su %.1f, quota %.2f", Ground.Range, Full, Ground.Point[2]));
	FLosSegmentRequest Through; Through.Id = 22;
	Through.Source[0] = 45.0; Through.Source[1] = 8.999; Through.Source[2] = 1160.0;
	Through.Destination[0] = 45.0; Through.Destination[1] = 9.001; Through.Destination[2] = 1160.0;
	const FLosResponse Blocked = AnswerLosSegment(Through, World, 0);
	const double ToCentre = (Fake.EntityPosition - MslPoint(45.0, 8.999, 1160.0)).Length();
	Check(Blocked.bValid && !Blocked.bVisible && Blocked.bEntityValid && Blocked.Entity == 3 && Near(Blocked.Range, ToCentre - 5.0, 0.05),
		"attraverso l'entita' 3: il colpo e' lei, a 5 m prima del suo centro", Fmt("%.2f m (centro a %.2f)", Blocked.Range, ToCentre));
	Through.bSourceEntity = true; Through.SourceEntity = 3;
	Through.Source[0] = 0.0; Through.Source[1] = 0.0; Through.Source[2] = 0.0;
	Through.Source[0] = -10.0;   // da 10 m dietro di lei (fuori dalla sua sfera) a 10 m davanti: la linea la attraversa
	Through.bDestinationEntity = true;
	Through.Destination[0] = 10.0; Through.Destination[1] = 0.0; Through.Destination[2] = 0.0;
	const FLosResponse FromBehind = AnswerLosSegment(Through, World, 0);
	Check(FromBehind.bValid && FromBehind.bVisible, "partendo dall'entita' (10 m dietro, assi suoi) la linea la attraversa: lei non si conta");
	FLosSegmentRequest Relative; Relative.Id = 24; Relative.bSourceEntity = true; Relative.bDestinationEntity = true; Relative.SourceEntity = 3;
	Relative.Source[0] = 20.0; Relative.Destination[0] = 20.0; Relative.Destination[2] = 2000.0;   // da 20 m davanti a 2000 m sotto, negli assi suoi
	Relative.DestinationEntity = 77;   // non valido: la destinazione e' negli assi della sorgente
	const FLosResponse RelativeR = AnswerLosSegment(Relative, World, 0);
	Check(RelativeR.bValid && !RelativeR.bVisible && Near(RelativeR.Range, 1000.0, 1.0),
		"destinazione negli assi dell'entita' sorgente (l'id di destinazione non valido): il terreno 1000 m sotto", Fmt("%.2f m", RelativeR.Range));

	FLosVectorRequest Lv; Lv.Id = 23; Lv.bExtended = true; Lv.Source[0] = 45.0; Lv.Source[1] = 9.02; Lv.Source[2] = 1160.0;
	Lv.Azimuth = 0.0f; Lv.Elevation = -90.0f; Lv.MinRange = 0.0f; Lv.MaxRange = 2000.0f;
	const FLosResponse Down = AnswerLosVector(Lv, World, 0);
	Check(Down.bValid && !Down.bVisible && Near(Down.Range, 1000.0, 1.0) && Near(Down.NormalElevation, 90.0, 0.5), "un vettore dritto in giu' da 1160 m: il terreno a 1000 m",
		Fmt("%.2f m", Down.Range));
	Lv.MaxRange = 500.0f;
	Check(AnswerLosVector(Lv, World, 0).bVisible, "con la distanza massima 500 m non ci arriva: visibile");
	Lv.Elevation = 0.0f; Lv.Azimuth = 90.0f; Lv.MaxRange = 2000.0f;
	Lv.Source[1] = 9.0 - 500.0 / 78846.8;   // ~500 m a ovest dell'entita' (un grado di longitudine a 45 gradi: ~78,8 km)
	const FLosResponse East = AnswerLosVector(Lv, World, 0);
	Check(East.bValid && !East.bVisible && East.bEntityValid && Near(East.Range, 495.0, 2.0), "verso est (azimut 90) a 500 m dall'entita': la colpisce a ~495 m",
		Fmt("%.2f m", East.Range));

	Section("Le risposte: segmenti di collisione");
	FFakeWorld Low = Fake;
	Low.EntityPosition = MslPoint(45.0, 9.0, 165.0);
	const FWorld LowWorld = Low.Make();
	std::map<uint32_t, FCollisionSegment> Segments;
	FCollisionSegment Leg; Leg.Entity = 3; Leg.Segment = 2; Leg.bEnabled = true; Leg.Z2 = 10.0f;
	Segments[3u * 256u + 2u] = Leg;
	FCollisionSegment Up = Leg; Up.Segment = 3; Up.Z2 = -10.0f;
	Segments[3u * 256u + 3u] = Up;
	const std::vector<FCollisionNotification> Hits = CheckCollisionSegments(Segments, LowWorld);
	Check(Hits.size() == 1 && Hits[0].Segment == 2 && !Hits[0].bEntity && Near(Hits[0].Distance, 5.0, 0.05),
		"un'entita' 5 m sopra il terreno: il segmento di 10 m in giu' lo tocca a 5 m, quello in su no", Hits.empty() ? "" : Fmt("%.3f m", Hits[0].Distance));

	Section("Le risposte nei byte");
	std::vector<uint8_t> Reply;
	FStartOfFrame Sof; Sof.IgFrame = 9; Sof.LastHostFrame = 0x1235;
	WriteStartOfFrame(Reply, Sof);
	WriteHatHotResponse(Reply, R);
	WriteLosResponse(Reply, Ground);
	for (const FCollisionNotification& N : Hits) { WriteCollisionNotification(Reply, N); }
	const FMessage Back = Parse(Reply);
	Check(Back.bHasStartOfFrame && Back.HatHotResponses.size() == 1 && Near(Back.HatHotResponses[0].Hat, R.Hat, 1e-9) && Back.LosResponses.size() == 1
		&& Near(Back.LosResponses[0].Point[2], Ground.Point[2], 1e-9) && Back.Collisions.size() == 1, "il messaggio di risposta si rilegge uguale");
}

// =============================================================================
//  Il confronto con il generatore Python
// =============================================================================

static void TestFixture(const char* Path)
{
	Section("Il confronto con il generatore Python (big-endian)");
	std::ifstream File(Path, std::ios::binary);
	const std::vector<uint8_t> Python((std::istreambuf_iterator<char>(File)), std::istreambuf_iterator<char>());
	Check(!Python.empty(), "il file scritto dal generatore Python", Path);
	if (Python.empty()) { return; }
	// Lo stesso messaggio scritto qui (geoworld/cigi.py, fixture_frame): deve venire byte per byte uguale.
	std::vector<uint8_t> Mine;
	FIgControl G = Operate(42, 1234567, true, true);
	G.Database = 5;
	WriteIgControl(Mine, G, true);
	FEntityControl E = Entity(1, 44.4949, 11.3426, 1500.0, 135.0f);
	E.Type = 7; E.Pitch = 5.0f; E.Roll = -10.0f; E.bExtrapolation = true;
	WriteEntityControl(Mine, E, true);
	FEntityControl Tank = Entity(2, 44.5, 11.35, 0.0, 30.0f);
	Tank.Type = 12; Tank.Clamp = 1;
	WriteEntityControl(Mine, Tank, true);
	FArticulatedPart Turret; Turret.Entity = 2; Turret.Part = 1; Turret.bYaw = true; Turret.Yaw = 45.0f;
	WriteArticulatedPart(Mine, Turret, true);
	FShortArticulatedPart Gun; Gun.Entity = 2; Gun.Part1 = 2; Gun.Dof1 = 5; Gun.Value1 = 8.0f; Gun.Dof2 = 0; Gun.bEnabled2 = false;
	WriteShortArticulatedPart(Mine, Gun, true);
	FComponentControl Lights; Lights.Component = EntityComponent::Lights; Lights.Instance = 1; Lights.State = 3;
	WriteComponentControl(Mine, Lights, true, true);
	FRateControl Rc; Rc.Entity = 1; Rc.XRate = 120.0f; Rc.bLocal = true;
	WriteRateControl(Mine, Rc, true);
	FCelestialSphere Cs; Cs.Hour = 18; Cs.Minute = 45; Cs.bDateValid = true; Cs.Date = EncodeDate(2025, 7, 1); Cs.StarIntensity = 100.0f;
	WriteCelestialSphere(Mine, Cs, true);
	FAtmosphere At; At.bModel = true; At.Humidity = 60; At.AirTemperature = 24.0f; At.Visibility = 20000.0f; At.WindSpeed = 4.0f; At.WindDirection = 225.0f;
	WriteAtmosphere(Mine, At, true);
	FWeatherControl Wc; Wc.Layer = 1; Wc.bEnabled = true; Wc.Coverage = 40.0f; Wc.Base = 1800.0f; Wc.Thickness = 1200.0f; Wc.Severity = 1;
	WriteWeatherControl(Mine, Wc, true);
	FViewDefinition Vd; Vd.View = 0; Vd.bLeft = Vd.bRight = Vd.bTop = Vd.bBottom = true; Vd.Left = -35.0f; Vd.Right = 35.0f; Vd.Top = 20.0f; Vd.Bottom = -20.0f;
	WriteViewDefinition(Mine, Vd, true);
	FViewControl Vc; Vc.View = 0; Vc.Entity = 1; Vc.bX = Vc.bZ = Vc.bPitch = true; Vc.X = 4.0f; Vc.Z = -1.0f; Vc.Pitch = -3.0f;
	WriteViewControl(Mine, Vc, true);
	FHatHotRequest Hh; Hh.Id = 1; Hh.Type = 2; Hh.bEntityCoordinates = true; Hh.Entity = 1; Hh.UpdatePeriod = 10;
	WriteHatHotRequest(Mine, Hh, true);
	FLosVectorRequest Lv; Lv.Id = 2; Lv.bExtended = true; Lv.bSourceEntity = true; Lv.SourceEntity = 1; Lv.Elevation = -30.0f; Lv.MaxRange = 10000.0f;
	WriteLosVectorRequest(Mine, Lv, true);
	size_t FirstDifference = Mine.size() == Python.size() ? Mine.size() : std::min(Mine.size(), Python.size());
	for (size_t I = 0; I < std::min(Mine.size(), Python.size()); ++I) { if (Mine[I] != Python[I]) { FirstDifference = I; break; } }
	Check(Mine == Python, "le due scritture indipendenti danno gli stessi byte",
		Fmt("%.0f byte (Python %.0f), primo diverso: %.0f", static_cast<double>(Mine.size()), static_cast<double>(Python.size()), static_cast<double>(FirstDifference)));
	const FMessage M = Parse(Python);
	FTranslator T;
	FTranslator::FOutput Out;
	T.Process(M, 0.0, Out);
	const FEntityUpdate* Plane = UpdateFor(Out, 1);
	const FEntityUpdate* Ground = UpdateFor(Out, 2);
	Check(M.bBigEndian && Plane && Ground && Plane->ModelId == 7 && Ground->bClampToGround && Ground->Articulations.size() == 2
		&& Plane->bHasAppearance && Plane->Appearance.bNavLights && Plane->Appearance.bAntiCollision && T.SkyTime().Hour == 18.75
		&& Near(T.Weather().CloudCover, 0.4, 1e-6) && T.Views().count(0) == 1 && Out.HatHot.size() == 1 && Out.LosVectors.size() == 1,
		"tradotto: l'aereo (modello 7, luci), il carro al suolo con torretta e cannone, le 18:45, le nuvole al 40%, la vista, le domande");
}

int main(int Argc, char** Argv)
{
	std::printf("=====================================================\n");
	std::printf(" GeoEntities -- CIGI 3.3: pacchetti, traduttore, risposte\n");
	std::printf("=====================================================\n");
	TestPackets();
	TestEntities();
	TestEnvironment();
	TestAnswers();
	if (Argc > 1) { TestFixture(Argv[1]); }
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
