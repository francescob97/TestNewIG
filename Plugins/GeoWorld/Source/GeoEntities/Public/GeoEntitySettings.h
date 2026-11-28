// =============================================================================
//  GeoEntitySettings.h -- Project Settings -> Plugins -> GeoWorld - Entita'.
//  STRATO: UNREAL.
//
//  Le stesse cose dei comandi geo.Entities.*, scritte una volta per tutte
//  (Config/DefaultGame.ini). I comandi le cambiano a caldo, per la sessione.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Engine/EngineTypes.h"

#include "GeoEntitySettings.generated.h"

UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "GeoWorld - Entita'"))
class GEOENTITIES_API UGeoEntitySettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override { return FName(TEXT("Plugins")); }

	/** All'avvio del Play si mette subito in ascolto della memoria condivisa (come geo.Entities.Listen). */
	UPROPERTY(Config, EditAnywhere, Category = "Sorgenti")
	bool bListenOnStart = false;

	/** Il nome della memoria condivisa: quello di `geoworld demo-entities --name`. */
	UPROPERTY(Config, EditAnywhere, Category = "Sorgenti")
	FString SharedMemoryName = TEXT("GeoWorldEntities");

	/** All'avvio del Play si mette in ascolto di un host CIGI (come geo.Cigi.Listen). */
	UPROPERTY(Config, EditAnywhere, Category = "CIGI")
	bool bCigiListenOnStart = false;

	/** La porta UDP su cui l'IG (GeoWorld) riceve i messaggi dell'host: 8004 per convenzione. */
	UPROPERTY(Config, EditAnywhere, Category = "CIGI", meta = (ClampMin = "1", ClampMax = "65535"))
	int32 CigiPort = 8004;

	/** La porta dell'host a cui rispondere (Start of Frame e risposte): 8005 per convenzione; 0 = la porta da cui scrive l'host. */
	UPROPERTY(Config, EditAnywhere, Category = "CIGI", meta = (ClampMin = "0", ClampMax = "65535"))
	int32 CigiReplyPort = 8005;

	/** La camera guarda dalla vista 0 di CIGI (attaccata all'entita' che dice l'host; di solito la 0, l'ownship). */
	UPROPERTY(Config, EditAnywhere, Category = "CIGI")
	bool bCigiDrivesCamera = true;

	/** Il cielo e il meteo seguono l'host (Celestial Sphere, Atmosphere, Weather Control). */
	UPROPERTY(Config, EditAnywhere, Category = "CIGI")
	bool bCigiDrivesEnvironment = true;

	/** L'ora di Celestial Sphere e' locale (falso: UTC, come vuole la ICD 3.3). */
	UPROPERTY(Config, EditAnywhere, Category = "CIGI")
	bool bCigiLocalTime = false;

	/**
	 * Le viste dell'host diverse da quella della camera si aprono in finestre
	 * loro (UGeoViewsSubsystem): i canali, lo specchietto, la vista
	 * dell'istruttore. Ognuna ridisegna la scena intera.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "CIGI")
	bool bCigiViewWindows = false;

	/** All'avvio del Play si mette in ascolto della rete DIS (come geo.Dis.Listen). */
	UPROPERTY(Config, EditAnywhere, Category = "DIS")
	bool bDisListenOnStart = false;

	/** La porta UDP di DIS: 3000 di solito (alcune reti usano 62040). */
	UPROPERTY(Config, EditAnywhere, Category = "DIS", meta = (ClampMin = "1", ClampMax = "65535"))
	int32 DisPort = 3000;

	/** L'esercitazione da ascoltare (0: tutte) e con cui si pubblica. */
	UPROPERTY(Config, EditAnywhere, Category = "DIS", meta = (ClampMin = "0", ClampMax = "255"))
	int32 DisExercise = 1;

	/** Dove si pubblica: il broadcast, un indirizzo, o un gruppo multicast (224-239.x.x.x: ci si unisce anche per ascoltare). */
	UPROPERTY(Config, EditAnywhere, Category = "DIS")
	FString DisAddress = TEXT("255.255.255.255");

	/** All'avvio (con l'ascolto) la camera si pubblica come un'entita' DIS. */
	UPROPERTY(Config, EditAnywhere, Category = "DIS")
	bool bDisPublishOnStart = false;

	/** Il nostro sito, applicazione, entita' in rete (sito e applicazione non devono essere di nessun altro). */
	UPROPERTY(Config, EditAnywhere, Category = "DIS", meta = (ClampMin = "1", ClampMax = "65534"))
	int32 DisSite = 1;
	UPROPERTY(Config, EditAnywhere, Category = "DIS", meta = (ClampMin = "1", ClampMax = "65534"))
	int32 DisApplication = 3001;
	UPROPERTY(Config, EditAnywhere, Category = "DIS", meta = (ClampMin = "1", ClampMax = "65534"))
	int32 DisEntity = 1;

	/** Il tipo della camera pubblicata, i sette numeri di DIS (di serie: un aereo, 1.2.105.1). */
	UPROPERTY(Config, EditAnywhere, Category = "DIS")
	FString DisPublishedKind = TEXT("1.2.105.1.0.0.0");

	/** Il nome (11 caratteri al massimo). */
	UPROPERTY(Config, EditAnywhere, Category = "DIS")
	FString DisMarking = TEXT("GEOWORLD");

	/** All'avvio del Play si entra nella federazione HLA (come geo.Hla.Join; serve GeoWorld compilato con un RTI). */
	UPROPERTY(Config, EditAnywhere, Category = "HLA")
	bool bHlaJoinOnStart = false;

	/** Il nome della federazione. */
	UPROPERTY(Config, EditAnywhere, Category = "HLA")
	FString HlaFederation = TEXT("GeoWorld");

	/** I moduli del FOM (i file .xml dell'RPR-FOM 2.0), separati da ';'. Vuoto: quelli della federazione che c'e' gia'. */
	UPROPERTY(Config, EditAnywhere, Category = "HLA")
	FString HlaFomModules;

	/** La connessione all'RTI (il "local settings designator": crcAddress=host:8989 per Pitch, rti://host per OpenRTI). Vuota: quella di serie. */
	UPROPERTY(Config, EditAnywhere, Category = "HLA")
	FString HlaConnect;

	/** Il nome del nostro federato. */
	UPROPERTY(Config, EditAnywhere, Category = "HLA")
	FString HlaFederateName = TEXT("GeoWorld-IG");

	/**
	 * La cartella dei modelli (fuori dal progetto va benissimo): i file delle
	 * regole della tabella (F16/f16.flt) partono da qui, e le texture che un
	 * modello nomina con il percorso di un'altra macchina si cercano qui per
	 * nome. Come geo.Entities.ModelFolder.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Modelli")
	FDirectoryPath ModelFolder;

	/**
	 * La tabella dei modelli (Entities/EntityModels.h): una regola per riga,
	 * "1.2.*.21  heli 12 11 3.5". Vuota: le forme di serie, una per dominio.
	 * Un percorso relativo e' dalla cartella del progetto.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Modelli", meta = (FilePathFilter = "txt"))
	FFilePath ModelTable;

	/** Fin dove un'entita' ha un attore (m). Oltre sta nel registro, ma non si disegna. */
	UPROPERTY(Config, EditAnywhere, Category = "Disegno", meta = (ClampMin = "100", ClampMax = "500000"))
	float ActorRadiusM = 30000.0f;

	/** Al massimo tanti attori, i piu' vicini (gli attori costano, i dati no: sezione 11). */
	UPROPERTY(Config, EditAnywhere, Category = "Disegno", meta = (ClampMin = "1", ClampMax = "10000"))
	int32 MaxActors = 400;

	/** Il nome sopra ogni entita'. */
	UPROPERTY(Config, EditAnywhere, Category = "Disegno")
	bool bLabels = true;

	/** Quanto dura il rientro su un aggiornamento nuovo (s). 0: si salta subito. */
	UPROPERTY(Config, EditAnywhere, Category = "Estrapolazione", meta = (ClampMin = "0", ClampMax = "5"))
	float BlendSeconds = 0.4f;

	/** Chi tace da tanto se ne va (s): il battito di DIS. */
	UPROPERTY(Config, EditAnywhere, Category = "Estrapolazione", meta = (ClampMin = "0.5", ClampMax = "600"))
	float TimeoutSeconds = 5.0f;
};
