// =============================================================================
//  GeoCigiSubsystem.h -- GeoWorld come generatore di immagini (IG) CIGI 3.3.
//  STRATO: UNREAL.
//
//  geo.Cigi.Listen apre la porta UDP (8004) e registra una sorgente presso
//  UGeoEntitySubsystem: le entita' dell'host arrivano come quelle della
//  memoria condivisa. Questo subsystem fa il resto, sul game thread:
//
//   - l'AMBIENTE: Celestial Sphere -> l'ora del cielo (UGeoSkySubsystem),
//     Atmosphere -> vento, temperatura, foschia, Weather Control -> nuvole,
//     precipitazione, fulmini, nebbia al suolo (UGeoWeatherSubsystem);
//   - la CAMERA: la vista scelta (la 0 di serie), attaccata all'entita' che
//     dice View Control (la 0, l'ownship, se l'host non dice altro), con il
//     campo di View Definition;
//   - le RISPOSTE, a ogni frame: Start of Frame per primo (il frame nostro,
//     l'ultimo frame dell'host), poi HAT/HOT, linee di vista e collisioni dei
//     segmenti, calcolate sul terreno e sulle entita' disegnate.
//
//  docs/cigi-design.md spiega le scelte; docs/manuale/22-cigi.md come si usa.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "Cigi/CigiTranslator.h"

#include <map>
#include <vector>

#include "GeoCigiSubsystem.generated.h"

class FGeoCigiLink;
struct FGeoCigiFrame;
class UGeoEntitySubsystem;

UCLASS()
class GEOENTITIES_API UGeoCigiSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return true; }

	/** In ascolto sulla porta UDP (8004), risposte alla porta dell'host (8005; 0 = quella da cui scrive). */
	bool Listen(int32 Port, int32 ReplyPort, FString& OutError);
	void Stop();
	bool IsListening() const { return Link.IsValid(); }

	/** La camera guarda dalla vista View (attaccata alla sua entita'). Spento: la camera torna libera. */
	void SetDriveCamera(bool bInDrive, int32 View);
	bool DrivesCamera() const { return bDriveCamera; }
	int32 GetCameraView() const { return CameraView; }
	/** L'entita' a cui e' attaccata la camera non si disegna (la camera e' dentro di lei). */
	void SetHideViewEntity(bool bInHide) { bHideViewEntity = bInHide; }
	bool HidesViewEntity() const { return bHideViewEntity; }
	/**
	 * Le viste dell'host diverse da quella della camera si aprono in finestre
	 * loro (UGeoViewsSubsystem, chiamate "CIGI<n>"), attaccate alle loro
	 * entita' e con il loro campo. Spento: le finestre si chiudono.
	 */
	void SetViewWindows(bool bInEnabled) { bViewWindows = bInEnabled; }
	bool OpensViewWindows() const { return bViewWindows; }
	/** Il cielo e il meteo seguono l'host. */
	void SetDriveEnvironment(bool bInDrive);
	bool DrivesEnvironment() const { return bDriveEnvironment; }
	/** L'ora di Celestial Sphere letta come locale (falso: UTC). */
	void SetLocalTime(bool bInLocal) { bLocalTime = bInLocal; bSkyDirty = Sky.bValid; }
	bool UsesLocalTime() const { return bLocalTime; }

	/** Per geo.Cigi.Status: la porta, l'host, i frame, le risposte, l'ambiente, le cose non gestite. */
	TArray<FString> Describe() const;
	/** Per geo.Cigi.Views: una riga per vista. */
	TArray<FString> DescribeViews() const;
	/** Per il riquadro: "CIGI: host 10.0.0.5, frame 1234". Vuota se non ascolta. */
	FString DescribeForHud() const;

private:
	void ApplyFrame(const FGeoCigiFrame& Frame);
	void ApplyEnvironment();
	void UpdateCamera(UGeoEntitySubsystem& Entities);
	void UpdateViewWindows(UGeoEntitySubsystem& Entities);
	void CloseViewWindows();
	void Reply(UGeoEntitySubsystem& Entities, double Now);
	GeoWorld::Cigi::FWorld MakeWorld(UGeoEntitySubsystem& Entities) const;
	void Note(const FString& Text);

	TSharedPtr<FGeoCigiLink, ESPMode::ThreadSafe> Link;
	uint32 SourceId = 0;

	bool bHaveIgControl = false;
	GeoWorld::Cigi::FIgControl LastIgControl;
	bool bHostBigEndian = false;
	double LastFrameSeconds = 0.0;
	uint64 FramesReceived = 0;

	GeoWorld::Cigi::FSkyTime Sky;
	GeoWorld::Cigi::FAtmosphereState Atmosphere;
	GeoWorld::Cigi::FWeatherState Weather;
	bool bSkyDirty = false, bAtmosphereDirty = false, bWeatherDirty = false;
	std::map<uint16_t, GeoWorld::Cigi::FView> Views;
	std::map<uint32_t, GeoWorld::Cigi::FCollisionSegment> Segments;
	std::vector<GeoWorld::Cigi::FHatHotRequest> PendingHatHot;
	std::vector<GeoWorld::Cigi::FLosSegmentRequest> PendingLosSegments;
	std::vector<GeoWorld::Cigi::FLosVectorRequest> PendingLosVectors;

	uint32 IgFrame = 0;
	uint64 HatHotAnswered = 0, LosAnswered = 0, CollisionsSent = 0, RequestsDropped = 0;

	bool bDriveCamera = true;
	int32 CameraView = 0;
	bool bHideViewEntity = true;
	bool bCameraAttachedByUs = false;
	bool bViewWindows = false;
	/** Ci sono finestre di CIGI aperte (da chiudere quando si spegne o ci si ferma). */
	bool bViewWindowsOpen = false;
	bool bDriveEnvironment = true;
	bool bLocalTime = false;
	double DefaultStarBrightness = -1.0;

	TArray<FString> RecentNotes;
};
