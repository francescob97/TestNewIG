// =============================================================================
//  Test di DIS (Dis/DisPdu.h, Dis/DisTranslator.h, Dis/DisPublisher.h), senza
//  Unreal.
//
//  Uso: geodis_tests [dis_fixture.bin]
//  Il file lo scrive open-dis (Tools/StandaloneTests/make_dis_fixture.py):
//  un'altra implementazione di DIS. Le stesse PDU scritte qui devono venire
//  uguali byte per byte.
// =============================================================================
#include "Dis/DisPdu.h"
#include "Dis/DisPublisher.h"
#include "Dis/DisTranslator.h"
#include "Entities/EntityRegistry.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace GeoWorld;
using namespace GeoWorld::Dis;
using GeoWorld::Core::FEcef;
using GeoWorld::Core::FGeodetic;
using GeoWorld::Entities::FQuatD;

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

static FEntityKind Kind(uint8_t K, uint8_t Domain, uint16_t Country, uint8_t Category, uint8_t Sub = 0, uint8_t Specific = 0, uint8_t Extra = 0)
{
	FEntityKind T;
	T.Kind = K; T.Domain = Domain; T.Country = Country; T.Category = Category; T.Subcategory = Sub; T.Specific = Specific; T.Extra = Extra;
	return T;
}

static FPdu Parse(const std::vector<uint8_t>& Bytes, size_t At = 0)
{
	FPdu P;
	std::string Error;
	if (!ParsePdu(Bytes.data() + At, Bytes.size() - At, P, Error)) { std::printf("    (errore di lettura: %s)\n", Error.c_str()); }
	return P;
}

// Le tre PDU del file di open-dis, scritte con i nostri scrittori (gli stessi valori di make_dis_fixture.py).
static FEntityStatePdu FixtureEntityState()
{
	FEntityStatePdu E;
	E.Header.Version = 7; E.Header.Exercise = 3; E.Header.Timestamp = 0x12345679;
	E.Id = FEntityId{ 42, 3001, 7 };
	E.Force = 2;
	E.Kind = Kind(1, 1, 225, 1, 1, 3, 0);
	E.Velocity[0] = 1.5f; E.Velocity[1] = -2.25f; E.Velocity[2] = 0.125f;
	E.Location[0] = 4472000.25; E.Location[1] = 601000.5; E.Location[2] = 4492000.75;
	E.Orientation[0] = 0.5f; E.Orientation[1] = -0.25f; E.Orientation[2] = 1.75f;
	E.Appearance = 0x201030;
	E.DeadReckoning.Algorithm = 4;
	E.DeadReckoning.Acceleration[0] = 0.5f; E.DeadReckoning.Acceleration[1] = 0.25f; E.DeadReckoning.Acceleration[2] = -0.125f;
	E.DeadReckoning.AngularVelocity[0] = 0.01f; E.DeadReckoning.AngularVelocity[1] = -0.02f; E.DeadReckoning.AngularVelocity[2] = 0.03f;
	E.MarkingCharacterSet = 1;
	E.Marking = "T-72 ALFA";
	E.Capabilities = 5;
	return E;
}

static FMunitionDescriptor FixtureMunition()
{
	FMunitionDescriptor M;
	M.Munition = Kind(2, 9, 225, 2, 1, 0, 0);
	M.Warhead = 1000; M.Fuse = 1100; M.Quantity = 1; M.Rate = 0;
	return M;
}

static FFirePdu FixtureFire()
{
	FFirePdu F;
	F.Header.Version = 7; F.Header.Exercise = 3; F.Header.Timestamp = 0x100;
	F.Shooter = FEntityId{ 42, 3001, 7 }; F.Target = FEntityId{ 42, 3001, 9 }; F.Munition = FEntityId{ 42, 3001, 100 }; F.Event = FEntityId{ 42, 3001, 55 };
	F.FireMissionIndex = 12;
	F.Location[0] = 4472010.0; F.Location[1] = 601010.0; F.Location[2] = 4492010.0;
	F.Descriptor = FixtureMunition();
	F.Velocity[0] = 800.0f; F.Velocity[1] = 0.0f; F.Velocity[2] = 10.0f;
	F.Range = 2500.0f;
	return F;
}

static FDetonationPdu FixtureDetonation()
{
	FDetonationPdu D;
	D.Header.Version = 7; D.Header.Exercise = 3; D.Header.Timestamp = 0x200;
	D.Shooter = FEntityId{ 42, 3001, 7 }; D.Target = FEntityId{ 42, 3001, 9 }; D.Munition = FEntityId{ 42, 3001, 100 }; D.Event = FEntityId{ 42, 3001, 55 };
	D.Velocity[0] = 750.0f; D.Velocity[1] = -5.0f; D.Velocity[2] = -20.0f;
	D.Location[0] = 4473000.5; D.Location[1] = 601500.25; D.Location[2] = 4492500.125;
	D.Descriptor = FixtureMunition();
	D.LocationInEntity[0] = 1.5f; D.LocationInEntity[1] = 0.0f; D.LocationInEntity[2] = -0.75f;
	D.Result = 1;
	return D;
}

// =============================================================================
//  Le PDU
// =============================================================================

static void TestPdus()
{
	Section("Le PDU: misure, offset, andata e ritorno");
	FEntityStatePdu E = FixtureEntityState();
	E.Parameters.push_back(ParameterFromArticulation(4096 + 11, 30.0));   // torretta, azimut 30 gradi
	E.Parameters.push_back(ParameterFromArticulation(4416 + 13, 12.5));   // cannone, elevazione
	FVariableParameter Store;
	Store.RecordType = 1;
	Store.ParameterType = 1;
	Store.StoreKind = Kind(2, 2, 225, 1, 2, 3, 0);
	E.Parameters.push_back(Store);
	std::vector<uint8_t> Bytes;
	WriteEntityState(Bytes, E);
	Check(Bytes.size() == 144 + 3 * 16 && Bytes[0] == 7 && Bytes[1] == 3 && Bytes[2] == 1 && Bytes[3] == 1 && Bytes[8] == 0 && Bytes[9] == 192,
		"Entity State: 144 byte + 16 per parametro; versione, esercitazione, tipo 1, famiglia 1, la lunghezza 192 nei byte 8-9");
	Check(Bytes[12] == 0 && Bytes[13] == 42 && Bytes[14] == 0x0B && Bytes[15] == 0xB9 && Bytes[19] == 3 && Bytes[20] == 1 && Bytes[22] == 0 && Bytes[23] == 225,
		"l'id 42:3001:7 big-endian dal byte 12, i parametri contati al byte 19, il paese 225 su due byte");
	// Il primo parametro: tipo 0, classe 4096 + metrica 11 = 0x100B, 30 gradi = 0,5236 rad (float 0x3F060A92).
	const bool bParameter = Bytes[144] == 0 && Bytes[148] == 0x00 && Bytes[149] == 0x00 && Bytes[150] == 0x10 && Bytes[151] == 0x0B
		&& Bytes[152] == 0x3F && Bytes[153] == 0x06 && Bytes[154] == 0x0A && Bytes[155] == 0x92 && Bytes[156] == 0 && Bytes[159] == 0;
	Check(bParameter, "la parte articolata: 0 | cambi | attaccata a | 00 00 10 0B | 3F 06 0A 92 (30 gradi in radianti) | imbottitura");
	Check(Bytes[176] == 1 && Bytes[183] == 1 && Bytes[184] == 2 && Bytes[185] == 2 && Bytes[187] == 225, "la parte agganciata: 1, la stazione 1, il tipo del carico");
	const FPdu P = Parse(Bytes);
	const FEntityStatePdu& R = P.EntityState;
	Check(P.Header.Type == PduType::EntityState && R.Id == E.Id && R.Force == 2 && R.Kind == E.Kind && R.Velocity[1] == -2.25f && R.Location[2] == 4492000.75
		&& R.Orientation[2] == 1.75f && R.Appearance == 0x201030 && R.DeadReckoning.Algorithm == 4 && R.DeadReckoning.AngularVelocity[2] == 0.03f
		&& R.Marking == "T-72 ALFA" && R.Capabilities == 5 && R.Parameters.size() == 3 && R.Parameters[2].StoreKind == Store.StoreKind
		&& R.Parameters[0].ParameterType == 4107, "riletta uguale, i parametri compresi");

	FEntityStateUpdatePdu U;
	U.Header.Exercise = 3;
	U.Id = FEntityId{ 1, 2, 3 };
	U.Location[0] = 1.0; U.Velocity[2] = 4.0f; U.Orientation[1] = 0.5f; U.Appearance = 7;
	U.Parameters.push_back(ParameterFromArticulation(4096 + 11, 10.0));
	std::vector<uint8_t> UpdateBytes;
	WriteEntityStateUpdate(UpdateBytes, U);
	const FPdu Pu = Parse(UpdateBytes);
	Check(UpdateBytes.size() == 72 + 16 && UpdateBytes[2] == 67 && Pu.EntityStateUpdate.Id == U.Id && Pu.EntityStateUpdate.Velocity[2] == 4.0f
		&& Pu.EntityStateUpdate.Appearance == 7 && Pu.EntityStateUpdate.Parameters.size() == 1, "Entity State Update (DIS 7): 72 byte + i parametri, tipo 67");

	Section("PDU rotte e sconosciute");
	FPdu Bad;
	std::string Error;
	const bool bShort = ParsePdu(Bytes.data(), 10, Bad, Error);
	std::vector<uint8_t> Broken = Bytes;
	Broken[0] = 3;
	const bool bVersion = ParsePdu(Broken.data(), Broken.size(), Bad, Error);
	const std::string VersionError = Error;
	const bool bTruncated = ParsePdu(Bytes.data(), 150, Bad, Error);
	Broken = Bytes;
	Broken[19] = 9;   // nove parametri dichiarati, tre presenti
	const bool bOverflow = ParsePdu(Broken.data(), Broken.size(), Bad, Error);
	const std::string OverflowError = Error;
	Broken = Bytes;
	Broken[2] = 26;   // Data PDU: non la leggiamo, ma non e' rotta
	const bool bOther = ParsePdu(Broken.data(), Broken.size(), Bad, Error);
	Check(!bShort && !bVersion && !bTruncated && !bOverflow && bOther && Bad.Header.Type == 26,
		"rifiutate: corta, versione 3, troncata, troppi parametri; un tipo che non leggiamo e' valida", VersionError + " / " + OverflowError);

	Section("I testi dei comandi");
	FEntityKind Parsed;
	FEntityId ParsedId;
	const bool bKind = ParseKindText("1.2.105.1", Parsed) && Parsed == Kind(1, 2, 105, 1);
	const bool bFull = ParseKindText("2.9.225.2.1.0.3", Parsed) && Parsed.Extra == 3 && Parsed.Country == 225;
	const bool bBadKind = !ParseKindText("1.2.3.4.5.6.7.8", Parsed) && !ParseKindText("1..2", Parsed) && !ParseKindText("1.300", Parsed) && !ParseKindText("", Parsed);
	const bool bId = ParseIdText("1:3001:7", ParsedId) && ParsedId == FEntityId{ 1, 3001, 7 };
	const bool bBadId = !ParseIdText("1:2", ParsedId) && !ParseIdText("1:2:3:4", ParsedId) && !ParseIdText("1:70000:3", ParsedId) && !ParseIdText("a:b:c", ParsedId);
	Check(bKind && bFull && bBadKind && bId && bBadId, "il tipo (1.2.105.1 = 1.2.105.1.0.0.0) e l'id (1:3001:7) dai comandi; quelli sbagliati rifiutati");

	Section("Il timestamp");
	const uint32_t Stamp = MakeTimestamp(1800.0, true);
	Check((Stamp & 1u) == 1u && Near(Entities::DisTimestampSeconds(Stamp), 1800.0, 2.0e-6) && (MakeTimestamp(1800.0, false) & 1u) == 0u
		&& Near(Entities::DisTimestampSeconds(MakeTimestamp(3600.0 + 12.5, true)), 12.5, 2.0e-6) && Near(Entities::DisTimestampSeconds(MakeTimestamp(-1.0, false)), 3599.0, 2.0e-6),
		"mezz'ora: 31 bit di unita' di 3600/2^31 s e il bit 'assoluto'; le ore in piu' si tolgono; -1 s e' 3599");
}

// =============================================================================
//  Il confronto con open-dis
// =============================================================================

static void TestFixture(const char* Path)
{
	Section("Il confronto con open-dis");
	std::ifstream File(Path, std::ios::binary);
	const std::vector<uint8_t> Theirs((std::istreambuf_iterator<char>(File)), std::istreambuf_iterator<char>());
	Check(Theirs.size() == 344, "il file di open-dis: tre PDU, 144 + 96 + 104 byte", Path);
	if (Theirs.size() != 344) { return; }
	std::vector<uint8_t> Mine;
	WriteEntityState(Mine, FixtureEntityState());
	WriteFire(Mine, FixtureFire());
	WriteDetonation(Mine, FixtureDetonation());
	size_t First = Mine.size();
	for (size_t I = 0; I < std::min(Mine.size(), Theirs.size()); ++I) { if (Mine[I] != Theirs[I]) { First = I; break; } }
	Check(Mine == Theirs, "le nostre tre PDU e quelle di open-dis: gli stessi byte", Fmt("primo diverso: %.0f su %.0f", static_cast<double>(First), static_cast<double>(Mine.size())));

	size_t At = 0;
	const FPdu A = Parse(Theirs, At);
	At += A.Header.Length;
	const FPdu B = Parse(Theirs, At);
	At += B.Header.Length;
	const FPdu C = Parse(Theirs, At);
	const FEntityStatePdu& E = A.EntityState;
	Check(A.Header.Type == 1 && E.Id == FEntityId{ 42, 3001, 7 } && E.Kind == Kind(1, 1, 225, 1, 1, 3, 0) && E.Location[0] == 4472000.25 && E.Orientation[0] == 0.5f
		&& E.Marking == "T-72 ALFA" && E.DeadReckoning.Acceleration[2] == -0.125f, "letta la Entity State di open-dis");
	Check(B.Header.Type == 2 && B.Fire.Shooter.Entity == 7 && B.Fire.Target.Entity == 9 && B.Fire.Event.Entity == 55 && B.Fire.FireMissionIndex == 12
		&& B.Fire.Descriptor.Warhead == 1000 && B.Fire.Range == 2500.0f && B.Fire.Location[2] == 4492010.0, "letta la Fire");
	Check(C.Header.Type == 3 && C.Detonation.Result == 1 && C.Detonation.LocationInEntity[2] == -0.75f && C.Detonation.Descriptor.Munition == Kind(2, 9, 225, 2, 1, 0, 0)
		&& C.Detonation.Location[1] == 601500.25, "letta la Detonation");

	FTranslator::FSettings Settings;
	Settings.SourceId = 4;
	FTranslator T(Settings);
	FTranslator::FOutput Out;
	T.Process(A, 100.0, Out);
	T.Process(B, 100.1, Out);
	T.Process(C, 100.2, Out);
	const FEntityUpdate* U = Out.Updates.empty() ? nullptr : &Out.Updates[0];
	Check(U && U->Label == "T-72 ALFA" && U->Force == Entities::EForce::Opposing && U->bClampToGround && U->Appearance.Damage == 2 && U->Appearance.bSmoke
		&& U->Appearance.bHeadLights && U->Appearance.bEngineOn && !U->Appearance.bTailLights && Out.Fires.size() == 1 && Out.Detonations.size() == 1
		&& Out.Detonations[0].bTarget && Out.Detonations[0].Target == T.KeyOf(FEntityId{ 42, 3001, 9 }),
		"tradotte: il carro (avversario, al suolo, danno 2, fumo, fari, motore acceso), lo sparo e la detonazione sul bersaglio");
}

// =============================================================================
//  Il traduttore
// =============================================================================

static FEntityStatePdu Tank(uint16_t Entity, uint32_t Timestamp)
{
	FEntityStatePdu E;
	E.Header.Exercise = 1;
	E.Header.Timestamp = Timestamp;
	E.Id = FEntityId{ 10, 20, Entity };
	E.Force = 1;
	E.Kind = Kind(1, 1, 105, 1);
	const FEcef Where = Core::GeodeticToEcef(FGeodetic::FromDegrees(45.0, 7.0, 300.0), Core::WGS84);
	E.Location[0] = Where.X; E.Location[1] = Where.Y; E.Location[2] = Where.Z;
	E.DeadReckoning.Algorithm = 2;
	E.Marking = "CARRO";
	return E;
}

static FPdu AsPdu(const FEntityStatePdu& E)
{
	std::vector<uint8_t> Bytes;
	WriteEntityState(Bytes, E);
	return Parse(Bytes);
}

static void TestTranslator()
{
	Section("Il traduttore: Entity State -> la forma canonica");
	FTranslator::FSettings Settings;
	Settings.SourceId = 4;
	FTranslator T(Settings);
	FTranslator::FOutput Out;
	FEntityStatePdu E = FixtureEntityState();
	E.Header.Exercise = 1;
	E.Parameters.push_back(ParameterFromArticulation(4096 + 11, 30.0));
	FVariableParameter Z;
	Z.ParameterType = 4096 + 9;   // la z della torretta: 0,3 m in giu'
	Z.Value = 0.3f;
	E.Parameters.push_back(Z);
	FVariableParameter Store;
	Store.RecordType = 1;
	Store.ParameterType = 2;
	Store.StoreKind = Kind(2, 2, 225, 1, 2);
	E.Parameters.push_back(Store);
	FVariableParameter Detached = Store;
	Detached.ParameterType = 3;
	Detached.ChangeOrDetached = 1;
	E.Parameters.push_back(Detached);
	T.Process(AsPdu(E), 10.0, Out);
	const FEntityUpdate* U = Out.Updates.empty() ? nullptr : &Out.Updates[0];
	const FQuatD Expected = Entities::OrientationFromDisEuler(Entities::FEuler{ 0.5f, -0.25f, 1.75f });
	Check(U && U->Key.Source == 4 && U->Key.Native == FEntityId{ 42, 3001, 7 }.Packed() && U->Kind == E.Kind && !U->bAboveSeaLevel
		&& U->State.Position.X == 4472000.25 && (U->State.Orientation.Conjugate() * Expected).AngleRad() < 1e-9 && U->State.Velocity.Y == -2.25
		&& U->Algorithm == Entities::EDeadReckoning::RVW && U->State.Acceleration.X == 0.5 && Near(U->State.AngularVelocity.Z, 0.03, 1e-7),
		"la chiave (sito:applicazione:entita'), ECEF cosi' com'e', gli angoli rispetto agli assi ECEF, RVW con l'accelerazione nel mondo");
	double Azimuth = -1, Height = -1;
	for (const Models::FArticulationValue& V : U ? U->Articulations : std::vector<Models::FArticulationValue>{})
	{
		if (V.Id == 4096 && V.Motion == Models::EMotion::Yaw) { Azimuth = V.Value; }
		if (V.Id == 4096 && V.Motion == Models::EMotion::Z) { Height = V.Value; }
	}
	Check(U && U->bArticulationsComplete && Near(Azimuth, 30.0, 1e-4) && Near(Height, -0.3, 1e-6),
		"le parti: l'azimut in radianti -> 30 gradi; la z 0,3 m in giu' -> -0,3; la lista intera (sostituisce)", Fmt("%.5f gradi, z %.3f", Azimuth, Height));
	Check(U && U->bHasStores && U->Stores.size() == 1 && U->Stores[0].Station == 2 && U->Stores[0].Kind == Store.StoreKind, "i carichi: la stazione 2; quello staccato no");
	Models::FArticulationValue Back;
	Check(ArticulationFromParameter(ParameterFromArticulation(4416 + 14, 7.5), Back) && Back.bRate && Back.Motion == Models::EMotion::Pitch && Near(Back.Value, 7.5, 1e-5),
		"andata e ritorno di una velocita' di elevazione (gradi al secondo)");

	Section("Il traduttore: l'accelerazione negli assi del corpo");
	// Una virata stabile: nel corpo la velocita' non cambia (ab = 0), il mondo vede la centripeta w x v.
	const FQuatD Level = Entities::OrientationFromLocalEuler(45.0 * Core::DegToRad, 7.0 * Core::DegToRad, Entities::FEuler{});
	const FEcef Velocity = Level.Rotate(FEcef{ 100.0, 0.0, 0.0 });
	const FEcef Rates{ 0.0, 0.0, 0.1 };
	const FEcef World = WorldAcceleration(Entities::EDeadReckoning::RVB, FEcef{}, Velocity, Level, Rates);
	const FEcef BodyWorld = Level.Conjugate().Rotate(World);
	Check(Near(World.Length(), 10.0, 1e-9) && Near(BodyWorld.Y, 10.0, 1e-9), "RVB con ab = 0, 100 m/s e 0,1 rad/s di imbardata: 10 m/s² verso DESTRA (la centripeta)");
	const FEcef Again = DisAcceleration(Entities::EDeadReckoning::RVB, World, Velocity, Level, Rates);
	Check(Again.Length() < 1e-9 && DisAcceleration(Entities::EDeadReckoning::RVW, World, Velocity, Level, Rates).X == World.X,
		"e ritorno: dal mondo al corpo di nuovo zero; negli algoritmi del mondo non si tocca");
	Entities::FEntityState Turning;
	Turning.Position = Core::GeodeticToEcef(FGeodetic::FromDegrees(45.0, 7.0, 1000.0), Core::WGS84);
	Turning.Orientation = Level;
	Turning.Velocity = Velocity;
	Turning.AngularVelocity = Rates;
	Turning.Acceleration = World;
	const double Radius = 100.0 / 0.1;
	const double Seconds = 3.14159265358979 / 0.1;   // mezzo giro
	const Entities::FEntityState Half = Entities::Extrapolate(Turning, Entities::EDeadReckoning::RVB, Seconds);
	Check(Near((Half.Position - Turning.Position).Length(), 2.0 * Radius, 0.05), "estrapolata con RVB: mezzo giro dopo e' a un diametro (2 km)",
		Fmt("%.3f m", (Half.Position - Turning.Position).Length()));

	Section("Il traduttore: il tempo di ogni simulatore");
	FTranslator Clock(Settings);
	const uint32_t T0 = MakeTimestamp(1000.0, false), T1 = MakeTimestamp(1000.5, false);
	Clock.Process(AsPdu(Tank(1, T0)), 50.0, Out);
	const double Time0 = Out.Updates.back().State.Time;
	Clock.Process(AsPdu(Tank(1, T1)), 50.5, Out);
	const double Time1 = Out.Updates.back().State.Time;
	FEntityStatePdu Other = Tank(2, MakeTimestamp(3000.0, false));
	Other.Id.Site = 99;   // un altro simulatore, con l'orologio 2000 s avanti
	Clock.Process(AsPdu(Other), 50.6, Out);
	const double TimeOther = Out.Updates.back().State.Time;
	Check(Near(Time1 - Time0, 0.5, 1e-5) && Near(Time0, 50.0, 1e-5) && Near(TimeOther, 50.6, 1e-5) && Clock.Senders() == 2,
		"due simulatori con orologi diversi: tutti e due portati nel NOSTRO orologio (mezzo secondo resta mezzo secondo)",
		Fmt("%.4f, %.4f, %.4f", Time0, Time1, TimeOther));
	Clock.Process(AsPdu(Tank(1, MakeTimestamp(3599.5, false))), 2650.0, Out);
	const double BeforeHour = Out.Updates.back().State.Time;
	Clock.Process(AsPdu(Tank(1, MakeTimestamp(0.5, false))), 2651.0, Out);
	Check(Near(Out.Updates.back().State.Time - BeforeHour, 1.0, 1e-4), "l'ora che scocca (3599,5 -> 0,5): un secondo dopo, non un'ora prima");
	FTranslator::FSettings NoStamps = Settings;
	NoStamps.bUseTimestamps = false;
	FTranslator Arrival(NoStamps);
	Arrival.Process(AsPdu(Tank(1, MakeTimestamp(123.0, false))), 77.0, Out);
	Check(Out.Updates.back().State.Time == 77.0, "senza timestamp: vale l'arrivo");

	Section("Il traduttore: se ne vanno, battito, filtri, aggiornamenti");
	FTranslator Life(Settings);
	Out = FTranslator::FOutput{};
	Life.Process(AsPdu(Tank(1, 0)), 0.0, Out);
	Out = FTranslator::FOutput{};
	Life.Tick(0.5, Out);
	const bool bQuiet = Out.Updates.empty();
	Life.Tick(1.1, Out);
	const bool bBeat = Out.Updates.size() == 1 && !Out.Updates[0].bHasState && !Out.Updates[0].bRemove;
	Out.Updates.clear();
	Life.Tick(12.5, Out);
	Check(bQuiet && bBeat && Out.Updates.size() == 1 && Out.Updates[0].bRemove && Life.ActiveEntities() == 0,
		"un battito vuoto al secondo per il registro; dopo 12 s di silenzio se ne va");
	FEntityStatePdu Gone = Tank(1, 0);
	Life.Process(AsPdu(Gone), 20.0, Out);
	Gone.Appearance = Appearance::Deactivated;
	Out = FTranslator::FOutput{};
	Life.Process(AsPdu(Gone), 20.1, Out);
	Check(Out.Updates.size() == 1 && Out.Updates[0].bRemove && Life.Stats().Removed == 1, "l'aspetto 'disattivata': se ne va subito");
	FEntityStateUpdatePdu Esu;
	Esu.Header.Exercise = 1;
	Esu.Id = FEntityId{ 10, 20, 5 };
	Esu.Location[0] = 6378137.0;
	std::vector<uint8_t> EsuBytes;
	WriteEntityStateUpdate(EsuBytes, Esu);
	Out = FTranslator::FOutput{};
	Life.Process(Parse(EsuBytes), 21.0, Out);
	const bool bIgnored = Out.Updates.empty() && Life.Stats().UnknownUpdates == 1;
	Life.Process(AsPdu(Tank(5, 0)), 21.1, Out);
	Out = FTranslator::FOutput{};
	Life.Process(Parse(EsuBytes), 21.2, Out);
	Check(bIgnored && Out.Updates.size() == 1 && Out.Updates[0].Label == "CARRO" && Out.Updates[0].Kind == Kind(1, 1, 105, 1)
		&& Out.Updates[0].State.Position.X == 6378137.0 && Out.Updates[0].Algorithm == Entities::EDeadReckoning::FPW,
		"Entity State Update: per chi non si conosce si aspetta; per chi si conosce, con il tipo, il nome e l'algoritmo di prima");
	FTranslator::FSettings Filters = Settings;
	Filters.Exercise = 2;
	Filters.OwnSite = 10;
	Filters.OwnApplication = 20;
	FTranslator Filtered(Filters);
	Out = FTranslator::FOutput{};
	Filtered.Process(AsPdu(Tank(1, 0)), 0.0, Out);   // esercitazione 1: un'altra
	FEntityStatePdu Mine = Tank(1, 0);
	Mine.Header.Exercise = 2;
	Filtered.Process(AsPdu(Mine), 0.0, Out);          // 10:20: le nostre
	FEntityStatePdu Theirs = Mine;
	Theirs.Id.Application = 21;
	Filtered.Process(AsPdu(Theirs), 0.0, Out);
	Check(Out.Updates.size() == 1 && Filtered.Stats().OtherExercise == 1 && Filtered.Stats().Own == 1,
		"un'altra esercitazione si salta; le nostre entita' (tornate in broadcast) si saltano");
	FEntityStatePdu Plane = Tank(7, 0);
	Plane.Kind = Kind(1, 2, 105, 1);
	Out = FTranslator::FOutput{};
	T.Process(AsPdu(Plane), 0.0, Out);
	Check(!Out.Updates.empty() && !Out.Updates[0].bClampToGround, "un aereo non si appoggia al terreno (un carro si')");

	Section("L'aspetto");
	const FEntityKind Air = Kind(1, 2, 105, 1), Land = Kind(1, 1, 105, 1), Sea = Kind(1, 3, 105, 1);
	const uint32_t AirBits = (3u << 3) | Appearance::Light13 | Appearance::Light14 | Appearance::Flaming | Appearance::PowerPlantOn | Appearance::Frozen;
	const Entities::FEntityAppearance AirLook = AppearanceFromBits(AirBits, Air);
	const Entities::FEntityAppearance LandLook = AppearanceFromBits(Appearance::Light12 | Appearance::Light14, Land);
	const Entities::FEntityAppearance SeaLook = AppearanceFromBits(Appearance::Light13, Sea);
	Check(AirLook.Damage == 3 && AirLook.bNavLights && AirLook.bAntiCollision && !AirLook.bLandingLights && AirLook.bFlames && AirLook.bEngineOn && AirLook.bFrozen
		&& LandLook.bHeadLights && LandLook.bBrakeLights && !LandLook.bTailLights && !LandLook.bEngineOn && SeaLook.bNavLights,
		"i bit 12-14 secondo il dominio: aria (atterraggio, navigazione, anticollisione), terra (fari, posteriori, stop), mare (luci di via)");
	Check(BitsFromAppearance(AirLook, Air) == AirBits && BitsFromAppearance(LandLook, Land) == (Appearance::Light12 | Appearance::Light14), "e ritorno, per chi pubblica");
}

// =============================================================================
//  Pubblicare
// =============================================================================

static void TestPublisher()
{
	Section("Pubblicare: quando mandare");
	FPublisher::FSettings Settings;
	Settings.Id = FEntityId{ 1, 3001, 1 };
	Settings.Kind = Kind(1, 2, 105, 1);
	FPublisher P(Settings);
	const FEcef Start = Core::GeodeticToEcef(FGeodetic::FromDegrees(45.0, 7.0, 1500.0), Core::WGS84);
	const FQuatD North = Entities::OrientationFromLocalEuler(45.0 * Core::DegToRad, 7.0 * Core::DegToRad, Entities::FEuler{});
	const FEcef Forward = North.Rotate(FEcef{ 1.0, 0.0, 0.0 });
	std::vector<uint8_t> Out;
	int Straight = 0;
	for (int Frame = 0; Frame <= 20 * 60; ++Frame)
	{
		Entities::FEntityState S;
		S.Time = Frame / 60.0;
		S.Position = Start + Forward * (100.0 * S.Time);
		S.Velocity = Forward * 100.0;
		S.Orientation = North;
		Straight += P.Update(S, 0, S.Time, false, Out) ? 1 : 0;
	}
	Check(Straight == 5 && std::string(P.LastReason()) == "battito", "dritti a 100 m/s per 20 s: la prima e un battito ogni 5 s (5 PDU, non 1200)", Fmt("%.0f PDU", Straight));

	FPublisher Turn(Settings);
	int TurnSends = 0;
	double WorstError = 0.0, WorstAngle = 0.0;
	Entities::FEntityState Last;
	const double Omega = 6.0 * Core::DegToRad, Speed = 100.0, Radius = Speed / Omega;
	const FEcef Right = North.Rotate(FEcef{ 0.0, 1.0, 0.0 });
	for (int Frame = 0; Frame <= 20 * 60; ++Frame)
	{
		const double Time = Frame / 60.0, Angle = Omega * Time;
		Entities::FEntityState S;
		S.Time = Time;
		S.Position = Start + Forward * (Radius * std::sin(Angle)) + Right * (Radius * (1.0 - std::cos(Angle)));
		S.Velocity = Forward * (Speed * std::cos(Angle)) + Right * (Speed * std::sin(Angle));
		S.Orientation = (North * Entities::FQuatD::FromAxisAngle(FEcef{ 0.0, 0.0, 1.0 }, Angle)).Normalized();
		if (Turn.Update(S, 0, Time, false, Out)) { ++TurnSends; Last = S; continue; }
		const Entities::FEntityState Guess = Entities::Extrapolate(Last, Entities::EDeadReckoning::FPW, Time - Last.Time);
		WorstError = std::max(WorstError, (Guess.Position - S.Position).Length());
		WorstAngle = std::max(WorstAngle, (Guess.Orientation.Conjugate() * S.Orientation).AngleRad());
	}
	Check(TurnSends > 20 && TurnSends < 200 && WorstError <= 1.0 && WorstAngle <= 3.0 * Core::DegToRad,
		"in virata (6 gradi/s) con FPW: si manda quando chi ascolta sbaglierebbe di piu' di 1 m o 3 gradi, e mai oltre",
		Fmt("%.0f PDU, errore massimo %.3f m, %.2f gradi", TurnSends, WorstError, WorstAngle * Core::RadToDeg));
	FPublisher::FSettings Smart = Settings;
	Smart.Algorithm = Entities::EDeadReckoning::RVB;
	FPublisher TurnRvb(Smart);
	int RvbSends = 0;
	for (int Frame = 0; Frame <= 20 * 60; ++Frame)
	{
		const double Time = Frame / 60.0, Angle = Omega * Time;
		Entities::FEntityState S;
		S.Time = Time;
		S.Position = Start + Forward * (Radius * std::sin(Angle)) + Right * (Radius * (1.0 - std::cos(Angle)));
		S.Velocity = Forward * (Speed * std::cos(Angle)) + Right * (Speed * std::sin(Angle));
		S.Orientation = (North * Entities::FQuatD::FromAxisAngle(FEcef{ 0.0, 0.0, 1.0 }, Angle)).Normalized();
		S.AngularVelocity = FEcef{ 0.0, 0.0, Omega };
		S.Acceleration = Forward * (-Speed * Omega * std::sin(Angle)) + Right * (Speed * Omega * std::cos(Angle));
		RvbSends += TurnRvb.Update(S, 0, Time, false, Out) ? 1 : 0;
	}
	Check(RvbSends < TurnSends / 4 && RvbSends >= 5, "la stessa virata con RVB (che conosce la rotazione): molte meno PDU, quasi solo i battiti",
		Fmt("%.0f contro %.0f", RvbSends, TurnSends));
	// Una torretta, un radar: gira su se stessa a 10 gradi/s senza spostarsi. Solo la soglia d'assetto la vede.
	FPublisher Spin(Settings);
	int SpinSends = 0;
	std::string SpinReason;
	for (int Frame = 0; Frame <= 6 * 60; ++Frame)
	{
		Entities::FEntityState S;
		S.Time = Frame / 60.0;
		S.Position = Start;
		S.Orientation = (North * Entities::FQuatD::FromAxisAngle(FEcef{ 0.0, 0.0, 1.0 }, 10.0 * Core::DegToRad * S.Time)).Normalized();
		if (Spin.Update(S, 0, S.Time, false, Out) && Frame > 0 && Frame < 4 * 60) { ++SpinSends; SpinReason = Spin.LastReason(); }
	}
	Check(SpinSends >= 10 && SpinSends <= 14 && SpinReason == "assetto", "gira su se stessa a 10 gradi/s, ferma: una PDU ogni ~0,3 s per l'assetto (3 gradi)",
		Fmt("%.0f PDU in 4 s", SpinSends));
	Entities::FEntityState Still;
	Still.Position = Start;
	Still.Orientation = North;
	FPublisher Look(Settings);
	Look.Update(Still, 0, 0.0, false, Out);
	Still.Time = 0.1;
	const bool bSame = Look.Update(Still, 0, 0.1, false, Out);
	Still.Time = 0.2;
	const bool bLights = Look.Update(Still, Appearance::Light13, 0.2, false, Out);
	Check(!bSame && bLights && std::string(Look.LastReason()) == "aspetto", "le luci accese: si manda subito");

	Section("Pubblicare: la PDU e chi la riceve");
	Entities::FEntityState Truth;
	Truth.Time = 3.0;
	Truth.Position = Start;
	Truth.Orientation = (North * Entities::FQuatD::FromAxisAngle(FEcef{ 0.0, 0.0, 1.0 }, 0.7)).Normalized();
	Truth.Velocity = Truth.Orientation.Rotate(FEcef{ 120.0, 0.0, 0.0 });
	Truth.AngularVelocity = FEcef{ 0.0, 0.0, 0.05 };
	Truth.Acceleration = WorldAcceleration(Entities::EDeadReckoning::RVB, FEcef{ 1.0, 0.0, 0.0 }, Truth.Velocity, Truth.Orientation, Truth.AngularVelocity);
	std::vector<uint8_t> Bytes;
	WriteEntityState(Bytes, TurnRvb.Build(Truth, 0, 1234.5, true));
	FTranslator::FSettings Receiver;
	Receiver.SourceId = 9;
	Receiver.bUseTimestamps = false;
	FTranslator T(Receiver);
	FTranslator::FOutput Received;
	T.Process(Parse(Bytes), 3.0, Received);
	const FEntityUpdate* U = Received.Updates.empty() ? nullptr : &Received.Updates[0];
	Check(U && U->Label == "GEOWORLD" && U->Algorithm == Entities::EDeadReckoning::RVB && (U->State.Position - Truth.Position).Length() < 1e-6
		&& (U->State.Orientation.Conjugate() * Truth.Orientation).AngleRad() < 1e-6 && (U->State.Velocity - Truth.Velocity).Length() < 1e-4
		&& (U->State.Acceleration - Truth.Acceleration).Length() < 1e-4,
		"la nostra PDU letta dal nostro traduttore: posizione, assetto (angoli di DIS), velocita', l'accelerazione RVB tornata nel mondo");
	const FPdu Raw = Parse(Bytes);
	Check((Raw.Header.Timestamp & 1u) == 1u && Near(Entities::DisTimestampSeconds(Raw.Header.Timestamp), 1234.5, 2e-6) && Raw.EntityState.DeadReckoning.Acceleration[0] == 1.0f,
		"il timestamp assoluto; nel pacchetto l'accelerazione e' quella del CORPO (1 m/s² in avanti)");

	Section("La velocita' della camera");
	FMotionEstimator Estimator;
	Entities::FEntityState Estimate;
	for (int Frame = 0; Frame <= 120; ++Frame)
	{
		const double Time = Frame / 60.0, Angle = 0.2 * Time;
		const FQuatD Q = (North * Entities::FQuatD::FromAxisAngle(FEcef{ 0.0, 0.0, 1.0 }, Angle)).Normalized();
		Estimate = Estimator.Update(Start + Forward * (50.0 * Time), Q, Time);
	}
	const FEcef Body = Estimate.Orientation.Conjugate().Rotate(Estimate.AngularVelocity);
	Check((Estimate.Velocity - Forward * 50.0).Length() < 0.05 && Near(Estimate.AngularVelocity.Z, 0.2, 1e-3) && Body.Length() > 0.0,
		"da pose a 60 Hz: 50 m/s e 0,2 rad/s di imbardata nel corpo, dopo due secondi", Fmt("%.4f m/s, %.5f rad/s", Estimate.Velocity.Length(), Estimate.AngularVelocity.Z));

	Section("Gli assi di una camera di Unreal -> l'orientamento");
	const FGeodetic Origin = FGeodetic::FromDegrees(41.9, 12.5, 0.0);
	const Core::FMat3 Basis = Core::MakeNeuBasis(Origin.LatRad, Origin.LonRad);
	std::mt19937 Random(7);
	std::uniform_real_distribution<double> Uniform(-1.0, 1.0);
	double Worst = 0.0;
	for (int Index = 0; Index < 500; ++Index)
	{
		const FQuatD Q = FQuatD{ Uniform(Random), Uniform(Random), Uniform(Random), Uniform(Random) }.Normalized();
		const Core::FMat3 Axes = Entities::ActorAxesInUnreal(Basis, Q);
		const FEcef Fwd{ Axes.M[0][0], Axes.M[0][1], Axes.M[0][2] }, Rgt{ Axes.M[1][0], Axes.M[1][1], Axes.M[1][2] }, Up{ Axes.M[2][0], Axes.M[2][1], Axes.M[2][2] };
		Worst = std::max(Worst, (Entities::OrientationFromActorAxes(Basis, Fwd, Rgt, Up).Conjugate() * Q).AngleRad());
	}
	Check(Worst < 1e-9, "500 orientamenti: dagli assi dell'attore (origine a Roma) e ritorno", Fmt("%.2e rad", Worst));
}

int main(int Argc, char** Argv)
{
	std::printf("=====================================================\n");
	std::printf(" GeoEntities -- DIS: PDU, traduttore, pubblicare\n");
	std::printf("=====================================================\n");
	TestPdus();
	TestTranslator();
	TestPublisher();
	if (Argc > 1) { TestFixture(Argv[1]); }
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
