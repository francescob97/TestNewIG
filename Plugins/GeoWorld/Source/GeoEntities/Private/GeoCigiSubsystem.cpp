#include "GeoCigiSubsystem.h"

#include "GeoCoreModule.h"
#include "GeoEntitySettings.h"
#include "GeoEntitySubsystem.h"
#include "GeoViewsSubsystem.h"
#include "Geo/Ellipsoid.h"
#include "Sky/Astronomy.h"
#include "Sky/GeoSkySubsystem.h"
#include "Sources/GeoCigiSource.h"
#include "Weather/GeoWeatherSubsystem.h"
#include "Weather/Precipitation.h"

#include "Engine/World.h"
#include "HAL/PlatformTime.h"

using namespace GeoWorld;

namespace
{
	/** L'host che tace da piu' di cosi' non riceve Start of Frame (s). */
	constexpr double CigiReplySilenceS = 2.0;
	/** Le domande da rispondere in un frame, al massimo (le altre si scartano, e lo si conta). */
	constexpr size_t CigiMaxRequestsPerFrame = 256;
	/** Oltre questa visibilita' (m) l'aria e' limpida: niente foschia. */
	constexpr double CigiClearAirM = 50000.0;
	/** La grandezza dei rovesci quando l'host non la dice (km). */
	constexpr double CigiShowerCellKm = 8.0;
	/** Quante cose non gestite tenere per geo.Cigi.Status. */
	constexpr int32 CigiRecentNotes = 8;
	/** Il proprietario delle finestre delle viste di CIGI in UGeoViewsSubsystem. */
	const TCHAR* const CigiViewOwner = TEXT("CIGI");

	Weather::EPrecipitationKind CigiPrecipitationKind(uint8_t Layer)
	{
		switch (Layer)
		{
		case Cigi::WeatherLayer::Rain: return Weather::EPrecipitationKind::Rain;
		case Cigi::WeatherLayer::Snow: return Weather::EPrecipitationKind::Snow;
		case Cigi::WeatherLayer::Hail: return Weather::EPrecipitationKind::Hail;
		default: return Weather::EPrecipitationKind::Auto;   // il nevischio: pioggia o neve secondo la temperatura
		}
	}

	FString CigiPrecipitationName(uint8_t Layer)
	{
		switch (Layer)
		{
		case Cigi::WeatherLayer::Rain: return TEXT("pioggia");
		case Cigi::WeatherLayer::Snow: return TEXT("neve");
		case Cigi::WeatherLayer::Sleet: return TEXT("nevischio");
		case Cigi::WeatherLayer::Hail: return TEXT("grandine");
		default: return TEXT("niente");
		}
	}
}

bool UGeoCigiSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) { return false; }
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE || World->WorldType == EWorldType::Editor);
}

void UGeoCigiSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UGeoEntitySubsystem>();
	const UGeoEntitySettings* Settings = GetDefault<UGeoEntitySettings>();
	bDriveCamera = Settings->bCigiDrivesCamera;
	bDriveEnvironment = Settings->bCigiDrivesEnvironment;
	bLocalTime = Settings->bCigiLocalTime;
	bViewWindows = Settings->bCigiViewWindows;
	const UWorld* World = GetWorld();
	if (Settings->bCigiListenOnStart && World && World->IsGameWorld())
	{
		FString Error;
		if (!Listen(Settings->CigiPort, Settings->CigiReplyPort, Error)) { UE_LOG(LogGeoWorld, Warning, TEXT("[GeoWorld] CIGI: %s"), *Error); }
	}
}

void UGeoCigiSubsystem::Deinitialize()
{
	Stop();
	Super::Deinitialize();
}

TStatId UGeoCigiSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UGeoCigiSubsystem, STATGROUP_Tickables);
}

// ============================================================================
//  Ascoltare
// ============================================================================

bool UGeoCigiSubsystem::Listen(int32 Port, int32 ReplyPort, FString& OutError)
{
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (!Entities) { OutError = TEXT("manca il subsystem delle entita'"); return false; }
	if (Link.IsValid())
	{
		if (Link->GetPort() == Port && Link->GetReplyPort() == ReplyPort && Entities->HasSource(SourceId)) { return true; }
		Stop();
	}
	TSharedRef<FGeoCigiLink, ESPMode::ThreadSafe> NewLink = MakeShared<FGeoCigiLink, ESPMode::ThreadSafe>(Port, ReplyPort);
	const uint32 NewId = Entities->ReserveSourceId();
	if (!Entities->AddSource(MakeUnique<FGeoCigiSource>(NewId, NewLink), OutError)) { return false; }
	Link = NewLink;
	SourceId = NewId;
	bHaveIgControl = false;
	FramesReceived = 0;
	IgFrame = 0;
	Views.clear();
	Segments.clear();
	PendingHatHot.clear();
	PendingLosSegments.clear();
	PendingLosVectors.clear();
	RecentNotes.Empty();
	return true;
}

void UGeoCigiSubsystem::Stop()
{
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (Entities)
	{
		if (Link.IsValid()) { Entities->RemoveSource(SourceId); }
		if (bCameraAttachedByUs) { Entities->DetachCamera(); }
	}
	bCameraAttachedByUs = false;
	CloseViewWindows();
	if (Link.IsValid()) { Link->CloseSocket(); }
	Link.Reset();
}

void UGeoCigiSubsystem::SetDriveCamera(bool bInDrive, int32 View)
{
	bDriveCamera = bInDrive;
	CameraView = FMath::Clamp(View, 0, 65535);
	if (!bDriveCamera && bCameraAttachedByUs)
	{
		UWorld* World = GetWorld();
		if (UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr) { Entities->DetachCamera(); }
		bCameraAttachedByUs = false;
	}
}

void UGeoCigiSubsystem::SetDriveEnvironment(bool bInDrive)
{
	bDriveEnvironment = bInDrive;
	// Riacceso: si rimette quello che l'host ha detto l'ultima volta.
	bSkyDirty = Sky.bValid;
	bAtmosphereDirty = Atmosphere.bValid;
	bWeatherDirty = Weather.bValid;
}

// ============================================================================
//  Il frame
// ============================================================================

void UGeoCigiSubsystem::Tick(float /*DeltaTime*/)
{
	if (!Link.IsValid()) { return; }
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (!Entities) { return; }
	if (!Entities->HasSource(SourceId))
	{
		// Qualcuno ha fermato tutte le sorgenti (geo.Entities.Stop): ci si ferma anche qui.
		bCameraAttachedByUs = false;
		Link->CloseSocket();
		Link.Reset();
		return;
	}
	FGeoCigiFrame Frame;
	while (Link->Frames.Dequeue(Frame)) { ApplyFrame(Frame); }
	if (bDriveEnvironment) { ApplyEnvironment(); }
	UpdateCamera(*Entities);
	UpdateViewWindows(*Entities);
	Reply(*Entities, FPlatformTime::Seconds());
}

void UGeoCigiSubsystem::ApplyFrame(const FGeoCigiFrame& Frame)
{
	++FramesReceived;
	bHaveIgControl = true;
	LastIgControl = Frame.IgControl;
	bHostBigEndian = Frame.bBigEndian;
	LastFrameSeconds = Frame.ReceivedSeconds;
	if (Frame.bSkyTimeChanged) { Sky = Frame.SkyTime; bSkyDirty = true; }
	if (Frame.bAtmosphereChanged) { Atmosphere = Frame.Atmosphere; bAtmosphereDirty = true; }
	if (Frame.bWeatherChanged) { Weather = Frame.Weather; bWeatherDirty = true; }
	if (Frame.bViewsChanged) { Views = Frame.Views; }
	if (Frame.bSegmentsChanged) { Segments = Frame.Segments; }
	const auto Append = [this](auto& Into, const auto& From)
	{
		for (const auto& Request : From)
		{
			if (Into.size() >= CigiMaxRequestsPerFrame) { ++RequestsDropped; continue; }
			Into.push_back(Request);
		}
	};
	Append(PendingHatHot, Frame.HatHot);
	Append(PendingLosSegments, Frame.LosSegments);
	Append(PendingLosVectors, Frame.LosVectors);
	for (const std::string& Text : Frame.Notes) { Note(UTF8_TO_TCHAR(Text.c_str())); }
}

void UGeoCigiSubsystem::Note(const FString& Text)
{
	UE_LOG(LogGeoWorld, Log, TEXT("[GeoWorld] CIGI: %s"), *Text);
	RecentNotes.Insert(Text, 0);
	if (RecentNotes.Num() > CigiRecentNotes) { RecentNotes.SetNum(CigiRecentNotes); }
}

void UGeoCigiSubsystem::ApplyEnvironment()
{
	UWorld* World = GetWorld();
	if (!World) { return; }
	if (bSkyDirty && Sky.bValid)
	{
		bSkyDirty = false;
		if (UGeoSkySubsystem* SkySystem = World->GetSubsystem<UGeoSkySubsystem>())
		{
			if (bLocalTime)
			{
				if (Sky.bDateValid) { SkySystem->SetLocalDate(Sky.Year, Sky.Month, Sky.Day); }
				SkySystem->SetLocalHour(Sky.Hour);
			}
			else if (Sky.bDateValid)
			{
				SkySystem->SetTimeUt(GeoWorld::Sky::JulianDay(Sky.Year, Sky.Month, Sky.Day + Sky.Hour / 24.0));
			}
			else
			{
				// Senza data: la stessa giornata (UT) del cielo, all'ora dell'host. Il giorno giuliano comincia a mezzogiorno.
				const double Midnight = FMath::FloorToDouble(SkySystem->GetTimeUt() - 0.5) + 0.5;
				SkySystem->SetTimeUt(Midnight + Sky.Hour / 24.0);
			}
			if (DefaultStarBrightness < 0.0) { DefaultStarBrightness = SkySystem->GetStarBrightness(); }
			SkySystem->SetStarBrightness(Sky.bStars ? DefaultStarBrightness * Sky.StarIntensity : 0.0);
		}
	}
	UGeoWeatherSubsystem* WeatherSystem = World->GetSubsystem<UGeoWeatherSubsystem>();
	if (!WeatherSystem) { return; }
	if (bAtmosphereDirty && Atmosphere.bValid)
	{
		bAtmosphereDirty = false;
		WeatherSystem->SetWind(Atmosphere.WindSpeedMs, Atmosphere.WindFromDeg);
		// La temperatura al livello del mare, con la diminuzione dell'atmosfera standard.
		WeatherSystem->SetTemperature(Atmosphere.TemperatureC, 6.5);
		WeatherSystem->SetHazeVisibility(Atmosphere.VisibilityM < CigiClearAirM ? Atmosphere.VisibilityM : 0.0);
	}
	if (bWeatherDirty && Weather.bValid)
	{
		bWeatherDirty = false;
		const double Thickness = Weather.CloudThicknessM > 0.0 ? Weather.CloudThicknessM : 1000.0;
		WeatherSystem->SetClouds(Weather.bClouds ? Weather.CloudCover : 0.0, Weather.CloudBaseM, Thickness);
		if (Weather.PrecipitationLayer == 0) { WeatherSystem->ClearPrecipitation(); }
		else
		{
			WeatherSystem->SetPrecipitation(CigiPrecipitationKind(Weather.PrecipitationLayer), Weather.PrecipitationRateMmH,
				Weather.PrecipitationCoverage, CigiShowerCellKm);
		}
		WeatherSystem->SetLightningActivity(Weather.bLightning ? 1.0 : 0.0);
		WeatherSystem->SetGroundFog(Weather.bGroundFog ? Weather.FogVisibilityM : 0.0, Weather.FogTopM);
	}
}

void UGeoCigiSubsystem::UpdateCamera(UGeoEntitySubsystem& Entities)
{
	if (!bDriveCamera) { return; }
	if (bCameraAttachedByUs && !Entities.IsCameraAttached())
	{
		// Qualcuno l'ha staccata (geo.Entities.Follow): la si lascia libera finche' non la si richiede.
		bCameraAttachedByUs = false;
		bDriveCamera = false;
		Note(TEXT("la camera e' stata presa da un altro comando: geo.Cigi.Camera 1 per riprenderla"));
		return;
	}
	// Senza View Control: la vista e' attaccata all'entita' 0 (l'ownship), nel suo punto di riferimento.
	Cigi::FView View;
	View.View = static_cast<uint16_t>(CameraView);
	const auto Found = Views.find(static_cast<uint16_t>(CameraView));
	if (Found != Views.end()) { View = Found->second; }
	const GeoWorld::Entities::FEntityKey Key{ SourceId, View.Entity };
	FVector Unused;
	FQuat UnusedRotation;
	if (!Entities.GetEntityWorldPose(Key, Unused, UnusedRotation)) { return; }
	Entities.AttachCamera(Key, FVector(View.Offset[0], View.Offset[1], View.Offset[2]), FRotator(View.Pitch, View.Yaw, View.Roll),
		View.bDefined ? View.HorizontalFov() : 0.0, bHideViewEntity);
	bCameraAttachedByUs = true;
}

void UGeoCigiSubsystem::UpdateViewWindows(UGeoEntitySubsystem& Entities)
{
	if (!bViewWindows)
	{
		CloseViewWindows();
		return;
	}
	UWorld* World = GetWorld();
	UGeoViewsSubsystem* ViewWindows = World ? World->GetSubsystem<UGeoViewsSubsystem>() : nullptr;
	if (!ViewWindows) { return; }
	const FString Owner = CigiViewOwner;
	TSet<FName> Wanted;
	for (const auto& Pair : Views)
	{
		const Cigi::FView& View = Pair.second;
		// La vista della camera la mostra gia' la finestra principale.
		if (bDriveCamera && static_cast<int32>(View.View) == CameraView) { continue; }
		const FName Name(*FString::Printf(TEXT("CIGI%d"), static_cast<int32>(View.View)));
		Wanted.Add(Name);

		// Il campo di View Definition (o quello di serie, 60 x 40, se l'host non l'ha mandato);
		// i pixel quadrati, 1280 di larghezza.
		GeoWorld::Views::FChannel Channel;
		Channel.Frustum.Left = View.Left;
		Channel.Frustum.Right = View.Right;
		Channel.Frustum.Bottom = View.Bottom;
		Channel.Frustum.Top = View.Top;
		const double TanWidth = FMath::Tan(FMath::DegreesToRadians(View.Right)) - FMath::Tan(FMath::DegreesToRadians(View.Left));
		const double TanHeight = FMath::Tan(FMath::DegreesToRadians(View.Top)) - FMath::Tan(FMath::DegreesToRadians(View.Bottom));
		Channel.Width = 1280;
		Channel.Height = FMath::Clamp(static_cast<int32>(FMath::RoundToDouble(1280.0 * TanHeight / FMath::Max(TanWidth, 1e-3))), 64, 4096);
		// Mirror Mode: 1 orizzontale, 2 verticale, 3 tutti e due.
		Channel.bMirror = (View.Mirror & 1) != 0;

		if (!ViewWindows->HasView(Name))
		{
			// Una finestra chiusa dall'utente resta chiusa: la vista c'e' ancora, e non si rifa'.
			if (!ViewWindows->AddView(Name, Channel, EGeoViewMount::Mondo, true, Owner)) { continue; }
		}
		else
		{
			ViewWindows->SetViewChannel(Name, Channel);
		}
		ViewWindows->SetViewMirror(Name, (View.Mirror & 1) != 0, (View.Mirror & 2) != 0);

		// La posa: la stessa formula della camera (AttachCamera), dall'entita' della vista.
		FVector Location;
		FQuat Rotation;
		const GeoWorld::Entities::FEntityKey Key{ SourceId, View.Entity };
		if (Entities.GetEntityViewPose(Key, FVector(View.Offset[0], View.Offset[1], View.Offset[2]), FRotator(View.Pitch, View.Yaw, View.Roll),
			Location, Rotation))
		{
			ViewWindows->SetViewWorldPose(Name, Location, Rotation);
		}
		bViewWindowsOpen = true;
	}
	// Le viste che l'host non ha piu' (o che ora sono la camera) si tolgono.
	for (const FName& Name : ViewWindows->GetViewNames(Owner))
	{
		if (!Wanted.Contains(Name)) { ViewWindows->RemoveView(Name); }
	}
}

void UGeoCigiSubsystem::CloseViewWindows()
{
	if (!bViewWindowsOpen) { return; }
	bViewWindowsOpen = false;
	UWorld* World = GetWorld();
	if (UGeoViewsSubsystem* ViewWindows = World ? World->GetSubsystem<UGeoViewsSubsystem>() : nullptr)
	{
		const FString Owner = CigiViewOwner;
		ViewWindows->RemoveViews(&Owner);
	}
}

Cigi::FWorld UGeoCigiSubsystem::MakeWorld(UGeoEntitySubsystem& Entities) const
{
	Cigi::FWorld World;
	UGeoEntitySubsystem* EntitiesPtr = &Entities;
	const uint32 Source = SourceId;
	World.Undulation = [EntitiesPtr](double LatDeg, double LonDeg) { return EntitiesPtr->GetGeoidUndulation(LatDeg, LonDeg); };
	World.Ground = [EntitiesPtr](double LatDeg, double LonDeg, double& OutHeight) { return EntitiesPtr->HeightOfTerrain(LatDeg, LonDeg, OutHeight); };
	World.EntityPose = [EntitiesPtr, Source](uint16_t Id, Core::FEcef& OutPosition, GeoWorld::Entities::FQuatD& OutOrientation)
	{
		return EntitiesPtr->GetEntityPoseEcef(GeoWorld::Entities::FEntityKey{ Source, Id }, OutPosition, OutOrientation);
	};
	World.Trace = [EntitiesPtr, Source](const Core::FEcef& From, const Core::FEcef& To, int32_t Ignore, Cigi::FHit& OutHit)
	{
		TArray<GeoWorld::Entities::FEntityKey> IgnoreKeys;
		if (Ignore >= 0) { IgnoreKeys.Add(GeoWorld::Entities::FEntityKey{ Source, static_cast<uint64_t>(Ignore) }); }
		UGeoEntitySubsystem::FQueryHit Hit;
		if (!EntitiesPtr->TraceSegment(From, To, true, true, IgnoreKeys, Hit)) { return false; }
		OutHit.Point = Hit.Point;
		OutHit.Normal = Hit.Normal;
		// Un'entita' di un'altra sorgente (la memoria condivisa) non ha un numero CIGI: per l'host e' "non un'entita'".
		OutHit.bEntity = !Hit.bTerrain && Hit.Entity.Source == Source && Hit.Entity.Native <= 0xFFFFu;
		OutHit.Entity = OutHit.bEntity ? static_cast<uint16_t>(Hit.Entity.Native) : 0;
		return true;
	};
	return World;
}

void UGeoCigiSubsystem::Reply(UGeoEntitySubsystem& Entities, double Now)
{
	FString Host;
	double Heard = 0.0;
	if (!bHaveIgControl || !Link->GetHost(Host, Heard) || Now - Heard > CigiReplySilenceS)
	{
		PendingHatHot.clear();
		PendingLosSegments.clear();
		PendingLosVectors.clear();
		return;
	}
	std::vector<uint8_t> Out;
	Cigi::FStartOfFrame Start;
	Start.IgFrame = ++IgFrame;
	Start.LastHostFrame = LastIgControl.HostFrame;
	// Non si caricano database: si conferma quello che l'host chiede.
	Start.Database = LastIgControl.Database;
	Start.Mode = LastIgControl.Mode;
	Start.bTimestampValid = true;
	Start.Timestamp = static_cast<uint32_t>(static_cast<uint64_t>(Now / Cigi::TimestampTick) & 0xFFFFFFFFull);
	Cigi::WriteStartOfFrame(Out, Start, bHostBigEndian);

	const uint32_t Frame = LastIgControl.HostFrame;
	if (!PendingHatHot.empty() || !PendingLosSegments.empty() || !PendingLosVectors.empty() || !Segments.empty())
	{
		const Cigi::FWorld World = MakeWorld(Entities);
		for (const Cigi::FHatHotRequest& Request : PendingHatHot) { Cigi::WriteHatHotResponse(Out, Cigi::AnswerHatHot(Request, World, Frame), bHostBigEndian); }
		for (const Cigi::FLosSegmentRequest& Request : PendingLosSegments) { Cigi::WriteLosResponse(Out, Cigi::AnswerLosSegment(Request, World, Frame), bHostBigEndian); }
		for (const Cigi::FLosVectorRequest& Request : PendingLosVectors) { Cigi::WriteLosResponse(Out, Cigi::AnswerLosVector(Request, World, Frame), bHostBigEndian); }
		HatHotAnswered += PendingHatHot.size();
		LosAnswered += PendingLosSegments.size() + PendingLosVectors.size();
		for (const Cigi::FCollisionNotification& Hit : Cigi::CheckCollisionSegments(Segments, World))
		{
			Cigi::WriteCollisionNotification(Out, Hit, bHostBigEndian);
			++CollisionsSent;
		}
	}
	PendingHatHot.clear();
	PendingLosSegments.clear();
	PendingLosVectors.clear();
	Link->SendToHost(Out);
}

// ============================================================================
//  Diagnostica
// ============================================================================

TArray<FString> UGeoCigiSubsystem::Describe() const
{
	TArray<FString> Lines;
	if (!Link.IsValid())
	{
		Lines.Add(TEXT("CIGI: fermo. geo.Cigi.Listen (e fuori: geoworld demo-cigi)"));
		return Lines;
	}
	const int32 ReplyPort = Link->GetReplyPort();
	Lines.Add(FString::Printf(TEXT("CIGI: in ascolto sulla porta %d, risposte alla porta %s dell'host"), Link->GetPort(),
		ReplyPort > 0 ? *FString::FromInt(ReplyPort) : TEXT("da cui scrive")));
	FString Host;
	double Heard = 0.0;
	if (!Link->GetHost(Host, Heard))
	{
		Lines.Add(TEXT("  nessun host finora"));
	}
	else
	{
		Lines.Add(FString::Printf(TEXT("  host %s, ultimo messaggio %.2f s fa; frame dell'host %u, modo %s, database %d, timestamp %s, estrapolazione %s"),
			*Host, FPlatformTime::Seconds() - Heard, LastIgControl.HostFrame,
			LastIgControl.Mode == 0 ? TEXT("standby") : LastIgControl.Mode == 2 ? TEXT("debug") : LastIgControl.Mode == 3 ? TEXT("offline") : TEXT("operate"),
			static_cast<int32>(LastIgControl.Database), LastIgControl.bTimestampValid ? TEXT("si'") : TEXT("no"), LastIgControl.bExtrapolation ? TEXT("si'") : TEXT("no")));
	}
	Lines.Add(FString::Printf(TEXT("  %llu messaggi; risposte: %u Start of Frame (%llu mandati, %llu errori), %llu HAT/HOT, %llu linee di vista, %llu collisioni%s"),
		FramesReceived, IgFrame, static_cast<unsigned long long>(Link->Sent.load()), static_cast<unsigned long long>(Link->SendErrors.load()),
		HatHotAnswered, LosAnswered, CollisionsSent,
		RequestsDropped > 0 ? *FString::Printf(TEXT(", %llu domande scartate (troppe in un frame)"), RequestsDropped) : TEXT("")));
	Lines.Add(FString::Printf(TEXT("  camera: %s; ambiente: %s; ora letta come %s"),
		bDriveCamera ? *FString::Printf(TEXT("vista %d%s"), CameraView, bHideViewEntity ? TEXT(" (l'entita' nascosta)") : TEXT("")) : TEXT("libera"),
		bDriveEnvironment ? TEXT("dell'host") : TEXT("nostro"), bLocalTime ? TEXT("locale") : TEXT("UTC")));
	if (Sky.bValid)
	{
		const int32 Hour = FMath::FloorToInt(Sky.Hour), Minute = FMath::RoundToInt((Sky.Hour - Hour) * 60.0);
		Lines.Add(FString::Printf(TEXT("  cielo: %02d:%02d%s"), Hour, Minute,
			Sky.bDateValid ? *FString::Printf(TEXT(" del %02d/%02d/%04d"), Sky.Day, Sky.Month, Sky.Year) : TEXT(" (senza data)")));
	}
	if (Atmosphere.bValid)
	{
		Lines.Add(FString::Printf(TEXT("  atmosfera: visibilita' %.1f km, vento %.1f m/s da %.0f gradi, %.1f gradi C, umidita' %.0f%%"),
			Atmosphere.VisibilityM / 1000.0, Atmosphere.WindSpeedMs, Atmosphere.WindFromDeg, Atmosphere.TemperatureC, Atmosphere.HumidityPercent));
	}
	if (Weather.bValid)
	{
		Lines.Add(FString::Printf(TEXT("  meteo: nuvole %s; precipitazione %s%s; nebbia al suolo %s%s"),
			Weather.bClouds ? *FString::Printf(TEXT("%.0f/8 da %.0f m, spesse %.0f m"), Weather.CloudCover * 8.0, Weather.CloudBaseM, Weather.CloudThicknessM) : TEXT("no"),
			*CigiPrecipitationName(Weather.PrecipitationLayer),
			Weather.PrecipitationLayer != 0 ? *FString::Printf(TEXT(" %.1f mm/h"), Weather.PrecipitationRateMmH) : TEXT(""),
			Weather.bGroundFog ? *FString::Printf(TEXT("%.0f m fino a %.0f m"), Weather.FogVisibilityM, Weather.FogTopM) : TEXT("no"),
			Weather.bLightning ? TEXT("; fulmini") : TEXT("")));
	}
	Lines.Add(FString::Printf(TEXT("  %d viste, %d segmenti di collisione"), static_cast<int32>(Views.size()), static_cast<int32>(Segments.size())));
	for (const FString& Text : RecentNotes) { Lines.Add(TEXT("  non gestito: ") + Text); }
	return Lines;
}

TArray<FString> UGeoCigiSubsystem::DescribeViews() const
{
	TArray<FString> Lines;
	if (Views.empty())
	{
		Lines.Add(TEXT("CIGI: nessuna vista dall'host (la camera, se la si guida, sta sull'entita' 0)"));
		return Lines;
	}
	for (const auto& Pair : Views)
	{
		const Cigi::FView& V = Pair.second;
		const bool bCamera = static_cast<int32>(V.View) == CameraView && bDriveCamera;
		Lines.Add(FString::Printf(TEXT("vista %d (gruppo %d)%s: entita' %d, spostamento %.2f %.2f %.2f m, imbardata %.1f beccheggio %.1f rollio %.1f; %s"),
			static_cast<int32>(V.View), static_cast<int32>(V.Group),
			bCamera ? TEXT(" [camera]") : (bViewWindows ? *FString::Printf(TEXT(" [finestra CIGI%d]"), static_cast<int32>(V.View)) : TEXT("")),
			static_cast<int32>(V.Entity),
			V.Offset[0], V.Offset[1], V.Offset[2], V.Yaw, V.Pitch, V.Roll,
			V.bDefined ? *FString::Printf(TEXT("campo %.1f x %.1f gradi, piani %.2f-%.0f m"), V.HorizontalFov(), V.VerticalFov(), V.Near, V.Far)
				: TEXT("campo non definito")));
	}
	return Lines;
}

FString UGeoCigiSubsystem::DescribeForHud() const
{
	if (!Link.IsValid()) { return FString(); }
	FString Host;
	double Heard = 0.0;
	if (!Link->GetHost(Host, Heard)) { return FString::Printf(TEXT("aspetto un host sulla porta %d"), Link->GetPort()); }
	const double Silence = FPlatformTime::Seconds() - Heard;
	if (Silence > CigiReplySilenceS) { return FString::Printf(TEXT("host %s muto da %.0f s"), *Host, Silence); }
	return FString::Printf(TEXT("host %s, frame %u"), *Host, LastIgControl.HostFrame);
}
