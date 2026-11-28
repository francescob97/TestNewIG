// =============================================================================
//  GeoTerrainMaterialFactory.cpp -- Crea M_GeoTerrain da codice.
//
//  PERCHE' ESISTE QUESTO FILE
//  Il materiale del drappeggio e' un .uasset, cioe' un file binario. Non puo'
//  nascere da codice sorgente, e chi ha scritto questo progetto non aveva
//  l'editor a disposizione per crearlo a mano. La via d'uscita e' fargli
//  costruire il materiale dall'editor stesso, una volta sola.
//
//  Se questo file non compila -- usa API di editor che non sono state provate --
//  NON e' un problema bloccante: il materiale si fa a mano in cinque nodi, e le
//  istruzioni sono in docs/fase6-verifica.md. E' per questo che sta in un file
//  suo e non dentro il modulo principale.
//
//  IL MATERIALE CHE COSTRUISCE
//
//      TextureCoordinate ---> Multiply ---> Add ---> TextureSampleParameter2D
//                                ^           ^          ("BaseColor")
//                                | B         | RG            |
//        VectorParameter --------+--> ComponentMask          v
//        ("DrapeUv")                                    Base Color
//
//  DrapeUv vale (offsetU, offsetV, scala, scala): le UV della mesh vengono
//  moltiplicate per la scala (componente B) e traslate dell'offset (componenti
//  R e G, estratte con una ComponentMask), che e' il ritaglio calcolato in
//  ImageryMapping.h.
//
//  LE STRADE (FASE 8)
//  Sopra la foto si compone una seconda texture, trasparente, con le strade:
//
//      colore = foto * (1 - Overlay.A * OverlayStrength) + Overlay.RGB * OverlayStrength
//
//  Overlay e' in alfa PREMOLTIPLICATO (il colore e' gia' moltiplicato per la
//  copertura: vedi Roads/RoadRasterizer.h), quindi la composizione e' una
//  moltiplicazione e una somma, senza divisioni. OverlayUv e' il ritaglio, come
//  DrapeUv. OverlayStrength vale 0 di default: una tile a cui nessuno ha dato
//  le strade mostra la foto e basta, anche se la texture di default del
//  parametro (quella del motore) non e' trasparente.
//
//  LE TRANSIZIONI MORBIDE
//  Quando una tile si affina, le figlie nascono con la forma, la luce e la
//  foto del padre e diventano se stesse in mezzo secondo. Il materiale lo fa
//  con due float per componente (Custom Primitive Data): Morph (0) sposta i
//  vertici sulla superficie del padre e ne mescola le normali, Fade (1)
//  mescola la foto attuale con la "precedente" (BaseColorPrevious...). Il
//  provider riconosce il materiale vecchio perche' non ha BaseColorPrevious.
//
//  IL BUG DELLA PRIMA VERSIONE, E PERCHE' IL PARAMETRO HA CAMBIATO NOME
//  La prima versione collegava all'Add l'uscita "R" del parametro. Un'uscita
//  di un solo canale e' uno SCALARE, e Unreal somma uno scalare a entrambe le
//  componenti di un float2: l'offset U finiva anche in V. Per ogni tile
//  vestita con un'immagine antenata (cioe' quasi tutte, con Sentinel a 10 m)
//  meta' dei ritagli prendeva il quarto sbagliato dell'immagine: un mosaico di
//  rettangoli fuori posto. Il parametro si chiamava UvOffsetScale; ora si
//  chiama DrapeUv, cosi' il provider riconosce un materiale vecchio (non ha
//  DrapeUv) e lo dice, invece di disegnare in silenzio il mosaico sbagliato.
//
//  L'ACQUA (FASE 9)
//  Lo stesso comando costruisce anche M_GeoWater, la collezione dei parametri
//  delle onde MPC_GeoWater e una texture di riposo lineare (T_GeoWaterDefault).
//  Il grafo dell'acqua e' spiegato sopra BuildWaterGraph, e il perche' delle
//  scelte in docs/fase9-design.md.
// =============================================================================
#include "CoreMinimal.h"

#if WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Texture2D.h"
#include "Geo/GeoUnits.h"
#include "GeoCoreModule.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant2Vector.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionFresnel.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionNormalize.h"
#include "Materials/MaterialExpressionOneMinus.h"
#include "Materials/MaterialExpressionPerInstanceCustomData.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSingleLayerWaterMaterialOutput.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionTransformPosition.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialParameterCollection.h"
#include "MaterialEditingLibrary.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
	const TCHAR* MaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoTerrain");
	const TCHAR* MaterialAssetName = TEXT("M_GeoTerrain");

	void Report(const FString& Message, const FColor& Colour = FColor::Cyan)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 12.0f, Colour, Message); }
	}

	/** Salva un asset (materiale, collezione, texture) nel suo package. */
	bool SaveAssetPackage(UPackage* Package, UObject* Asset, bool bIsNew, const TCHAR* PackagePath)
	{
		Package->MarkPackageDirty();
		if (bIsNew) { FAssetRegistryModule::AssetCreated(Asset); }

		const FString FileName = FPackageName::LongPackageNameToFilename(
			PackagePath, FPackageName::GetAssetPackageExtension());

		FSavePackageArgs Arguments;
		Arguments.TopLevelFlags = RF_Public | RF_Standalone;
		Arguments.SaveFlags = SAVE_NoError;

		return UPackage::SavePackage(Package, Asset, *FileName, Arguments);
	}

	// -------------------------------------------------------------------------
	//  Piccoli attrezzi per costruire i grafi senza ripetere ogni volta tre
	//  righe di cast. Un nodo che non si crea lascia Ok a false: il grafo si
	//  costruisce lo stesso fino in fondo, e alla fine si dice che e' fallito.
	// -------------------------------------------------------------------------
	struct FGraph
	{
		UMaterial* Material = nullptr;
		bool bOk = true;

		template <typename T>
		T* Make(int32 X, int32 Y)
		{
			T* Node = Cast<T>(UMaterialEditingLibrary::CreateMaterialExpression(Material, T::StaticClass(), X, Y));
			if (!Node) { bOk = false; }
			return Node;
		}

		void Connect(UMaterialExpression* From, const TCHAR* Output, UMaterialExpression* To, const TCHAR* Input)
		{
			if (!From || !To) { bOk = false; return; }
			UMaterialEditingLibrary::ConnectMaterialExpressions(From, Output, To, Input);
		}

		void Connect(UMaterialExpression* From, const TCHAR* Output, EMaterialProperty Property)
		{
			if (!From) { bOk = false; return; }
			UMaterialEditingLibrary::ConnectMaterialProperty(From, Output, Property);
		}

		/** Un parametro scalare letto dai Custom Primitive Data del componente. */
		UMaterialExpressionScalarParameter* PrimitiveData(const TCHAR* Name, uint8 Index, int32 X, int32 Y)
		{
			UMaterialExpressionScalarParameter* Node = Make<UMaterialExpressionScalarParameter>(X, Y);
			if (Node)
			{
				Node->ParameterName = Name;
				Node->DefaultValue = 0.0f;
				Node->bUseCustomPrimitiveData = true;
				Node->PrimitiveDataIndex = Index;
			}
			return Node;
		}

		/**
		 * uv = TexCoord[0] * Param.B + Param.RG, e il campionamento della texture
		 * `TextureName` con quelle uv. Ritorna il campionatore.
		 *
		 * La scala e' la stessa sui due assi, quindi uno scalare (l'uscita "B")
		 * va bene: moltiplicato per un float2 scala entrambe le componenti. Per
		 * l'offset invece serve un float2 VERO, da qui la maschera RG: e' il
		 * pezzo che mancava nella prima versione (vedi in cima al file).
		 */
		UMaterialExpressionTextureSampleParameter2D* WindowedSample(
			UMaterialExpression* Coordinates, const TCHAR* WindowName, const TCHAR* TextureName, int32 X, int32 Y)
		{
			UMaterialExpressionVectorParameter* Window = Make<UMaterialExpressionVectorParameter>(X - 850, Y + 150);
			UMaterialExpressionComponentMask* OffsetMask = Make<UMaterialExpressionComponentMask>(X - 400, Y + 150);
			UMaterialExpressionMultiply* Scale = Make<UMaterialExpressionMultiply>(X - 400, Y);
			UMaterialExpressionAdd* Offset = Make<UMaterialExpressionAdd>(X - 200, Y);
			UMaterialExpressionTextureSampleParameter2D* Sampler = Make<UMaterialExpressionTextureSampleParameter2D>(X, Y);
			if (!bOk) { return nullptr; }

			// Valore di riposo: nessun ritaglio. Cosi' il materiale e' guardabile
			// nell'editor anche senza che nessuno gli passi dei parametri.
			Window->ParameterName = WindowName;
			Window->DefaultValue = FLinearColor(0.0f, 0.0f, 1.0f, 1.0f);
			OffsetMask->R = true;
			OffsetMask->G = true;
			OffsetMask->B = false;
			OffsetMask->A = false;
			Sampler->ParameterName = TextureName;
			// Color = sRGB: foto e strade dipinte sono codificate sRGB.
			Sampler->SamplerType = SAMPLERTYPE_Color;

			Connect(Coordinates, TEXT(""), Scale, TEXT("A"));
			Connect(Window, TEXT("B"), Scale, TEXT("B"));
			Connect(Window, TEXT(""), OffsetMask, TEXT(""));
			Connect(Scale, TEXT(""), Offset, TEXT("A"));
			Connect(OffsetMask, TEXT(""), Offset, TEXT("B"));
			Connect(Offset, TEXT(""), Sampler, TEXT("UVs"));
			return Sampler;
		}

		/**
		 * La foto con le strade dipinte sopra:
		 *     colore = foto * (1 - strade.A * forza) + strade.RGB * forza
		 * Le strade sono in alfa PREMOLTIPLICATO (Roads/RoadRasterizer.h): una
		 * moltiplicazione e una somma, senza divisioni.
		 */
		UMaterialExpression* PhotoWithRoads(UMaterialExpression* Coordinates,
		                                    const TCHAR* DrapeWindow, const TCHAR* DrapeTexture,
		                                    const TCHAR* OverlayWindow, const TCHAR* OverlayTexture,
		                                    const TCHAR* StrengthName, int32 X, int32 Y)
		{
			UMaterialExpression* Photo = WindowedSample(Coordinates, DrapeWindow, DrapeTexture, X, Y);
			UMaterialExpression* Roads = WindowedSample(Coordinates, OverlayWindow, OverlayTexture, X, Y + 350);
			UMaterialExpressionScalarParameter* Strength = Make<UMaterialExpressionScalarParameter>(X, Y + 650);
			UMaterialExpressionMultiply* AlphaTimesStrength = Make<UMaterialExpressionMultiply>(X + 250, Y + 500);
			UMaterialExpressionOneMinus* PhotoWeight = Make<UMaterialExpressionOneMinus>(X + 400, Y + 500);
			UMaterialExpressionMultiply* PhotoPart = Make<UMaterialExpressionMultiply>(X + 550, Y);
			UMaterialExpressionMultiply* RoadPart = Make<UMaterialExpressionMultiply>(X + 400, Y + 350);
			UMaterialExpressionAdd* Composite = Make<UMaterialExpressionAdd>(X + 700, Y + 150);
			if (!bOk) { return nullptr; }

			// Vale 0 di default: una tile a cui nessuno ha dato le strade mostra
			// la foto e basta, anche se la texture di default del parametro
			// (quella del motore) non e' trasparente.
			Strength->ParameterName = StrengthName;
			Strength->DefaultValue = 0.0f;

			Connect(Roads, TEXT("A"), AlphaTimesStrength, TEXT("A"));
			Connect(Strength, TEXT(""), AlphaTimesStrength, TEXT("B"));
			Connect(AlphaTimesStrength, TEXT(""), PhotoWeight, TEXT(""));
			Connect(Photo, TEXT(""), PhotoPart, TEXT("A"));
			Connect(PhotoWeight, TEXT(""), PhotoPart, TEXT("B"));
			Connect(Roads, TEXT(""), RoadPart, TEXT("A"));
			Connect(Strength, TEXT(""), RoadPart, TEXT("B"));
			Connect(PhotoPart, TEXT(""), Composite, TEXT("A"));
			Connect(RoadPart, TEXT(""), Composite, TEXT("B"));
			return Composite;
		}

		/**
		 * Il GEOMORPHING nella posizione: il vertice scende di Delta * Morph
		 * lungo l'alto LOCALE della tile, cioe' torna sulla superficie del padre
		 * quando Morph = 1. Delta e' in TexCoord[2].G, in metri; la
		 * trasformazione locale -> mondo del componente ha gia' dentro la scala
		 * metri -> unita' Unreal, e la rotazione del frame NEU della tile.
		 */
		UMaterialExpression* MorphOffset(UMaterialExpression* Morph, int32 X, int32 Y)
		{
			UMaterialExpressionTextureCoordinate* MorphData = Make<UMaterialExpressionTextureCoordinate>(X - 800, Y);
			UMaterialExpressionComponentMask* Delta = Make<UMaterialExpressionComponentMask>(X - 600, Y);
			UMaterialExpressionMultiply* Scaled = Make<UMaterialExpressionMultiply>(X - 400, Y);
			UMaterialExpressionMultiply* Down = Make<UMaterialExpressionMultiply>(X - 250, Y);
			UMaterialExpressionConstant2Vector* Horizontal = Make<UMaterialExpressionConstant2Vector>(X - 250, Y + 150);
			UMaterialExpressionAppendVector* LocalOffset = Make<UMaterialExpressionAppendVector>(X - 100, Y);
			UMaterialExpressionTransform* ToWorld = Make<UMaterialExpressionTransform>(X, Y);
			if (!bOk) { return nullptr; }

			MorphData->CoordinateIndex = 2;
			Delta->R = false;
			Delta->G = true;
			Delta->B = false;
			Delta->A = false;
			Down->ConstB = -1.0f;
			Horizontal->R = 0.0f;
			Horizontal->G = 0.0f;
			ToWorld->TransformSourceType = TRANSFORMSOURCE_Local;
			ToWorld->TransformType = TRANSFORM_World;

			Connect(MorphData, TEXT(""), Delta, TEXT(""));
			Connect(Delta, TEXT(""), Scaled, TEXT("A"));
			Connect(Morph, TEXT(""), Scaled, TEXT("B"));
			Connect(Scaled, TEXT(""), Down, TEXT("A"));
			Connect(Horizontal, TEXT(""), LocalOffset, TEXT("A"));
			Connect(Down, TEXT(""), LocalOffset, TEXT("B"));
			Connect(LocalOffset, TEXT(""), ToWorld, TEXT(""));
			return ToWorld;
		}
	};


	/** Il nome del materiale che si sta costruendo, per i messaggi. */
	FString MaterialName(const FGraph& G) { return G.Material ? G.Material->GetName() : FString(TEXT("?")); }

	/** Un'uscita precisa di un nodo: il nodo e l'indice dell'uscita. */
	struct FPin
	{
		UMaterialExpression* Node = nullptr;
		int32 Output = 0;
	};

	/** Un ingresso di un nodo Custom: il nome che ha nell'HLSL e cosa ci arriva. */
	struct FNamedPin
	{
		const TCHAR* Name = nullptr;
		FPin Pin;
	};

	/**
	 * L'uscita con questi canali (per esempio RGBA = tutti e quattro), o
	 * INDEX_NONE. Si cerca per MASCHERA e non per nome: i nomi delle uscite
	 * ("RGBA", "RGB"...) non sono un contratto del motore, le maschere si'.
	 */
	int32 FindOutputByChannels(UMaterialExpression* Node, bool bR, bool bG, bool bB, bool bA)
	{
		if (!Node) { return INDEX_NONE; }
		const TArray<FExpressionOutput>& Outputs = Node->GetOutputs();
		for (int32 Index = 0; Index < Outputs.Num(); ++Index)
		{
			const FExpressionOutput& Output = Outputs[Index];
			if (Output.Mask == 0) { continue; }
			if ((Output.MaskR != 0) == bR && (Output.MaskG != 0) == bG
				&& (Output.MaskB != 0) == bB && (Output.MaskA != 0) == bA)
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}

	/**
	 * Accende un flag di "Usage" del materiale cercandolo PER NOME fra le sue
	 * proprieta' (per esempio "bUsedWithVolumetricCloud").
	 *
	 * NOTA UE: i flag di Usage dicono al motore per quali tipi di geometria
	 * compilare il materiale. Alcuni l'editor li accende da solo quando il
	 * materiale viene usato; altri no, e il componente allora disegna il
	 * materiale di ripiego e lo scrive in rosso. Per nome e non con il campo
	 * C++: se in questa versione del motore il flag non c'e', il file compila lo
	 * stesso e il messaggio lo dice.
	 */
	bool SetUsageFlag(UMaterial* Material, const TCHAR* PropertyName)
	{
		FBoolProperty* Flag = Material ? FindFProperty<FBoolProperty>(UMaterial::StaticClass(), FName(PropertyName)) : nullptr;
		if (!Flag)
		{
			Report(FString::Printf(TEXT("%s: questa versione del motore non ha il flag %s (accendilo a mano in Details > Usage, se c'e')."),
				Material ? *Material->GetName() : TEXT("?"), PropertyName), FColor::Yellow);
			return false;
		}
		Flag->SetPropertyValue_InContainer(Material, true);
		return true;
	}

	/**
	 * Un nodo Custom (HLSL scritto a mano) con gli ingressi dati per nome.
	 * Gli ingressi si collegano direttamente (FExpressionInput::Connect),
	 * senza cercarli per nome: cosi' non dipende da come l'editor chiama i
	 * pin.
	 */
	UMaterialExpressionCustom* MakeCustom(FGraph& G, const TCHAR* Description, const TCHAR* Code,
	                                      ECustomMaterialOutputType OutputType,
	                                      const TArray<FNamedPin>& Inputs, int32 X, int32 Y)
	{
		UMaterialExpressionCustom* Custom = G.Make<UMaterialExpressionCustom>(X, Y);
		if (!Custom) { return nullptr; }
		Custom->Description = Description;
		Custom->Code = Code;
		Custom->OutputType = OutputType;
		Custom->Inputs.Reset();
		for (const FNamedPin& Input : Inputs)
		{
			if (!Input.Pin.Node)
			{
				G.bOk = false;
				Report(FString::Printf(TEXT("%s: manca il nodo per l'ingresso %s di %s."), *MaterialName(G), Input.Name, Description),
					FColor::Red);
				continue;
			}
			FCustomInput& New = Custom->Inputs.AddDefaulted_GetRef();
			New.InputName = FName(Input.Name);
			New.Input.Connect(Input.Pin.Output, Input.Pin.Node);
		}
		return Custom;
	}

	/** Collega un'uscita precisa di un nodo a un ingresso del materiale (per nome dell'uscita). */
	void ConnectPinToProperty(FGraph& G, FPin Pin, EMaterialProperty Property)
	{
		if (!Pin.Node || !Pin.Node->GetOutputs().IsValidIndex(Pin.Output)) { G.bOk = false; return; }
		const FString OutputName = Pin.Node->GetOutputs()[Pin.Output].OutputName.ToString();
		G.Connect(Pin.Node, *OutputName, Property);
	}

	/**
	 * La posizione nel mondo come float3 normale (centimetri), per i nodi
	 * Custom.
	 *
	 * NOTA UE: la posizione nel mondo e' in "Large World Coordinates" (una
	 * coppia di float, per i mondi grandi). Il nodo Custom non la vuole: a
	 * seconda della versione del motore la riceverebbe come un tipo LWC, e
	 * "P.xy" non compilerebbe. TruncateLWC la porta a un float normale. Qui il
	 * float basta: il rebase tiene il mondo vicino all'origine (entro poche
	 * decine di km, cioe' millimetri di errore).
	 *
	 * Il nodo si cerca PER NOME a runtime invece di includerne l'header: se in
	 * questa versione non ci fosse, il file compila lo stesso e la posizione va
	 * al Custom cosi' com'e' (e l'Output Log lo dice).
	 */
	FPin TruncatedWorldPosition(FGraph& G, bool bWithoutOffsets, int32 X, int32 Y)
	{
		UMaterialExpressionWorldPosition* Position = G.Make<UMaterialExpressionWorldPosition>(X - 250, Y);
		if (!Position) { return FPin{}; }
		if (bWithoutOffsets) { Position->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets; }
		if (UClass* TruncateClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionTruncateLWC")))
		{
			UMaterialExpression* Truncate = UMaterialEditingLibrary::CreateMaterialExpression(G.Material, TruncateClass, X, Y);
			if (Truncate && UMaterialEditingLibrary::ConnectMaterialExpressions(Position, TEXT(""), Truncate, TEXT("")))
			{
				return FPin{ Truncate, 0 };
			}
		}
		UE_LOG(LogGeoWorld, Warning, TEXT("%s: nodo TruncateLWC non disponibile, la posizione va al Custom com'e'."), *MaterialName(G));
		return FPin{ Position, 0 };
	}

	/** Un parametro di una Material Parameter Collection. */
	FPin CollectionParameter(FGraph& G, UMaterialParameterCollection* Collection, const FString& Name, int32 X, int32 Y)
	{
		UMaterialExpressionCollectionParameter* Node = G.Make<UMaterialExpressionCollectionParameter>(X, Y);
		if (!Node || !Collection) { G.bOk = false; return FPin{}; }
		Node->Collection = Collection;
		Node->ParameterName = FName(*Name);
		Node->ParameterId = Collection->GetParameterId(Node->ParameterName);
		if (!Node->ParameterId.IsValid())
		{
			G.bOk = false;
			Report(FString::Printf(TEXT("%s: %s non ha il parametro %s."), *MaterialName(G), *Collection->GetName(), *Name), FColor::Red);
		}
		return FPin{ Node, 0 };
	}

	/**
	 * Crea la collezione, o le AGGIUNGE solo i parametri mancanti: quelli che
	 * ci sono tengono il loro Id, e i materiali che li usano restano collegati.
	 */
	UMaterialParameterCollection* CreateOrUpdateCollection(const TCHAR* PackagePath, const TCHAR* AssetName,
	                                                       const TArray<TPair<FName, FLinearColor>>& Wanted)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), PackagePath, AssetName), nullptr, LOAD_NoWarn | LOAD_Quiet);
		const bool bIsNew = (Collection == nullptr);
		UPackage* Package = nullptr;
		if (bIsNew)
		{
			Package = CreatePackage(PackagePath);
			if (!Package) { Report(FString::Printf(TEXT("%s: non riesco a creare il package."), AssetName), FColor::Red); return nullptr; }
			Collection = NewObject<UMaterialParameterCollection>(Package, AssetName, RF_Public | RF_Standalone);
			if (!Collection) { Report(FString::Printf(TEXT("%s: non riesco a crearla."), AssetName), FColor::Red); return nullptr; }
		}
		else
		{
			Package = Collection->GetOutermost();
		}

		int32 Added = 0;
		for (const TPair<FName, FLinearColor>& Parameter : Wanted)
		{
			const bool bPresent = Collection->VectorParameters.ContainsByPredicate(
				[&Parameter](const FCollectionVectorParameter& Existing) { return Existing.ParameterName == Parameter.Key; });
			if (bPresent) { continue; }
			// Il costruttore di FCollectionVectorParameter crea gia' un Id nuovo.
			FCollectionVectorParameter& New = Collection->VectorParameters.AddDefaulted_GetRef();
			New.ParameterName = Parameter.Key;
			New.DefaultValue = Parameter.Value;
			++Added;
		}

		if (bIsNew || Added > 0)
		{
			Collection->PostEditChange();
			if (!SaveAssetPackage(Package, Collection, bIsNew, PackagePath))
			{
				Report(FString::Printf(TEXT("%s costruita ma NON salvata: salvala tu dal Content Browser."), AssetName), FColor::Yellow);
			}
		}
		if (bIsNew) { Report(FString::Printf(TEXT("%s creata in /GeoWorld/Materials."), AssetName)); }
		else if (Added > 0) { Report(FString::Printf(TEXT("%s: aggiunti %d parametri."), AssetName, Added)); }
		return Collection;
	}

	// -------------------------------------------------------------------------
	//  IL METEO SUL SUOLO: bagnato e innevato (docs/meteo-design.md)
	// -------------------------------------------------------------------------

	const TCHAR* WeatherCollectionPackagePath = TEXT("/GeoWorld/Materials/MPC_GeoWeather");
	const TCHAR* WeatherCollectionAssetName = TEXT("MPC_GeoWeather");
	/** La texture di riposo delle mappe del meteo (la grandine al suolo, le nuvole): tutto zero, lineare. */
	const TCHAR* WeatherDefaultTexturePackagePath = TEXT("/GeoWorld/Materials/T_GeoWeatherDefault");
	const TCHAR* WeatherDefaultTextureAssetName = TEXT("T_GeoWeatherDefault");

	/**
	 * La collezione del meteo. La scrive UGeoWeatherSubsystem una volta per
	 * frame; la leggono il terreno e le strade (suolo bagnato, neve) e le
	 * particelle della precipitazione.
	 *
	 *   GroundWeather = (bagnato 0..1, quota della neve m s.l.m., transizione m, neve 0..1)
	 *   GroundFrame   = (geoide all'origine m, raggio terrestre m, 0, 0)
	 *   GroundIce     = (ghiaccio 0..1, sopra che quota m s.l.m., transizione m, 0)
	 *   GroundHailMap = (centro della mappa della grandine, nord ed est m negli assi di Unreal, lato m, correzione dell'est)
	 *   PrecipRain/Snow/Hail       = (fase nord, est, su in m, densita' 0..1)
	 *   PrecipRainVel/SnowVel/HailVel = (velocita' nord, est, su in m/s, dimensione m)
	 *   PrecipBox     = (scatola nord, est, su in m, luminosita')
	 *   PrecipMix     = (frazione pioggia, neve, grandine, 0)
	 *   CloudMap, CloudShift, CloudLayer, CloudLook, CloudFlash, CloudFair =
	 *                   le nuvole: Weather/Clouds.h, FCloudShaderParameters
	 *   VegetationWind = (vento a 10 m verso nord, verso est in m/s, raffica 0..1,
	 *                   orologio in s): lo scrive UGeoVegetationSubsystem
	 *   SkySun        = (direzione del sole nel mondo, luce 0..1)
	 *   SkyMoon       = (direzione della luna nel mondo, raggio in radianti)
	 *   SkyEquatorX/Y/Z = le righe della rotazione mondo -> cielo equatoriale (le stelle)
	 *   SkyNight      = (stelle 0..1, sole del livello in lux, finestre accese 0..1, cielo sereno 0..1)
	 *                   tutti scritti da UGeoSkySubsystem
	 *
	 * I valori di riposo non fanno niente: suolo asciutto, neve a 100 km,
	 * nessuna particella, nessuna nuvola (la soglia dei cumuli a 2: mai).
	 */
	UMaterialParameterCollection* CreateOrUpdateWeatherCollection()
	{
		TArray<TPair<FName, FLinearColor>> Wanted;
		Wanted.Emplace(FName(TEXT("GroundWeather")), FLinearColor(0.0f, 100000.0f, 150.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("GroundFrame")), FLinearColor(47.0f, 6371000.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("GroundIce")), FLinearColor(0.0f, 100000.0f, 100.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("GroundHailMap")), FLinearColor(0.0f, 0.0f, 1.0f, 1.0f));
		for (const TCHAR* Name : { TEXT("PrecipRain"), TEXT("PrecipSnow"), TEXT("PrecipHail") })
		{
			Wanted.Emplace(FName(Name), FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		}
		Wanted.Emplace(FName(TEXT("PrecipRainVel")), FLinearColor(0.0f, 0.0f, -5.0f, 0.2f));
		Wanted.Emplace(FName(TEXT("PrecipSnowVel")), FLinearColor(0.0f, 0.0f, -1.0f, 0.012f));
		Wanted.Emplace(FName(TEXT("PrecipHailVel")), FLinearColor(0.0f, 0.0f, -14.0f, 0.008f));
		Wanted.Emplace(FName(TEXT("PrecipBox")), FLinearColor(50.0f, 50.0f, 30.0f, 1.0f));
		Wanted.Emplace(FName(TEXT("PrecipMix")), FLinearColor(1.0f, 0.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("CloudMap")), FLinearColor(0.0f, 0.0f, 1.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("CloudShift")), FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("CloudLayer")), FLinearColor(1500.0f, 6000.0f, 2.0f, 1200.0f));
		Wanted.Emplace(FName(TEXT("CloudLook")), FLinearColor(0.03f, 47.0f, 975.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("CloudFlash")), FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("CloudFair")), FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("VegetationWind")), FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		// Il cielo di riposo: sole allo zenit, luna sotto la Terra, niente stelle ne' finestre.
		Wanted.Emplace(FName(TEXT("SkySun")), FLinearColor(0.0f, 0.0f, 1.0f, 1.0f));
		Wanted.Emplace(FName(TEXT("SkyMoon")), FLinearColor(0.0f, 0.0f, -1.0f, 0.0045f));
		Wanted.Emplace(FName(TEXT("SkyEquatorX")), FLinearColor(1.0f, 0.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("SkyEquatorY")), FLinearColor(0.0f, 1.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("SkyEquatorZ")), FLinearColor(0.0f, 0.0f, 1.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("SkyNight")), FLinearColor(0.0f, 10.0f, 0.0f, 1.0f));
		// Le stelle vere e i pianeti (Sky/StarShader.inl): x 2 catalogo e
		// pianeti, 1 solo i pianeti, 0 niente; la magnitudine limite; quanta
		// luce; un pixel in radianti.
		Wanted.Emplace(FName(TEXT("SkyStars")), FLinearColor(0.0f, 6.0f, 0.0f, 0.001f));
		// I lampioni (Roads/StreetLightShader.inl). StreetLights: la luce che
		// c'e' (lux), il fattore della mattina, la luce al piede di un palo, la
		// riduzione del flusso (0 = spenti: il default). StreetLightView: un
		// pixel in radianti, i pixel minimi, il lato da vicino (m), di quanti
		// punti avvicinarli alla camera.
		Wanted.Emplace(FName(TEXT("StreetLights")), FLinearColor(100000.0f, 1.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("StreetLightView")), FLinearColor(0.001f, 2.5f, 0.8f, 2.0f));
		return CreateOrUpdateCollection(WeatherCollectionPackagePath, WeatherCollectionAssetName, Wanted);
	}

	/**
	 * Il suolo sotto il meteo: il colore e la ruvidita' di una superficie
	 * (terreno o strada) diventano bagnati, ghiacciati, coperti di grandine o
	 * innevati. Il testo e' Weather/GroundShader.inl, fatto stringa dal
	 * preprocessore: lo stesso che i test compilano come C++
	 * (geoweather_main.cpp, sezione 18). Li' c'e' anche il perche' di ogni riga.
	 */
#define GEO_GROUND_SHADER(...) #__VA_ARGS__
	const char* GroundShaderCode =
#include "Weather/GroundShader.inl"
		;
#undef GEO_GROUND_SHADER

	/**
	 * Mette il meteo fra un colore (e una ruvidita') e le uscite del
	 * materiale. Senza MPC_GeoWeather collega il colore cosi' com'e': il
	 * terreno funziona lo stesso, asciutto.
	 */
	void ConnectGroundWeather(FGraph& G, FPin Colour, FPin Roughness, float ConstantRoughness, int32 X, int32 Y)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherCollectionPackagePath, WeatherCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		UTexture2D* DefaultTexture = LoadObject<UTexture2D>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherDefaultTexturePackagePath, WeatherDefaultTextureAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection || !DefaultTexture)
		{
			Report(FString::Printf(TEXT("%s: mancano MPC_GeoWeather o T_GeoWeatherDefault, niente meteo sul suolo."), *MaterialName(G)), FColor::Yellow);
			ConnectPinToProperty(G, Colour, MP_BaseColor);
			if (Roughness.Node) { ConnectPinToProperty(G, Roughness, MP_Roughness); }
			return;
		}

		if (!Roughness.Node)
		{
			UMaterialExpressionConstant* Constant = G.Make<UMaterialExpressionConstant>(X - 300, Y + 150);
			if (Constant) { Constant->R = ConstantRoughness; }
			Roughness = FPin{ Constant, 0 };
		}
		UMaterialExpressionConstant* UuPerMetre = G.Make<UMaterialExpressionConstant>(X - 300, Y + 300);
		UMaterialExpressionVertexNormalWS* Normal = G.Make<UMaterialExpressionVertexNormalWS>(X - 300, Y + 400);
		UMaterialExpressionPixelDepth* Depth = G.Make<UMaterialExpressionPixelDepth>(X - 300, Y + 1050);
		UMaterialExpressionTextureObjectParameter* Hail = G.Make<UMaterialExpressionTextureObjectParameter>(X - 300, Y + 1150);
		if (!G.bOk) { return; }
		UuPerMetre->R = static_cast<float>(GeoWorld::Units::MetersToUu);
		// La grandine posata (FGeoHailMap): dati, non colori. Lineare, e lineare il riposo.
		Hail->ParameterName = TEXT("GroundHail");
		Hail->Texture = DefaultTexture;
		Hail->SamplerType = SAMPLERTYPE_LinearColor;

		TArray<FNamedPin> Inputs;
		Inputs.Add(FNamedPin{ TEXT("Colour"), Colour });
		Inputs.Add(FNamedPin{ TEXT("Rough"), Roughness });
		Inputs.Add(FNamedPin{ TEXT("Normal"), FPin{ Normal, 0 } });
		Inputs.Add(FNamedPin{ TEXT("Pos"), TruncatedWorldPosition(G, false, X - 300, Y + 500) });
		Inputs.Add(FNamedPin{ TEXT("Ground"), CollectionParameter(G, Collection, TEXT("GroundWeather"), X - 300, Y + 650) });
		Inputs.Add(FNamedPin{ TEXT("Frame"), CollectionParameter(G, Collection, TEXT("GroundFrame"), X - 300, Y + 750) });
		Inputs.Add(FNamedPin{ TEXT("IceState"), CollectionParameter(G, Collection, TEXT("GroundIce"), X - 300, Y + 850) });
		Inputs.Add(FNamedPin{ TEXT("HailMap"), CollectionParameter(G, Collection, TEXT("GroundHailMap"), X - 300, Y + 950) });
		// Nel nodo Custom una texture si chiama come l'ingresso ("Hail") e il suo campionatore "HailSampler".
		Inputs.Add(FNamedPin{ TEXT("Hail"), FPin{ Hail, 0 } });
		Inputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });
		Inputs.Add(FNamedPin{ TEXT("Depth"), FPin{ Depth, 0 } });
		const FString Code(ANSI_TO_TCHAR(GroundShaderCode));
		UMaterialExpressionCustom* Weather = MakeCustom(G, TEXT("Meteo sul suolo: bagnato, ghiaccio, grandine, neve"), *Code,
			CMOT_Float4, Inputs, X, Y);
		UMaterialExpressionComponentMask* ColourMask = G.Make<UMaterialExpressionComponentMask>(X + 300, Y);
		UMaterialExpressionComponentMask* RoughMask = G.Make<UMaterialExpressionComponentMask>(X + 300, Y + 150);
		if (!G.bOk) { return; }
		ColourMask->R = true;
		ColourMask->G = true;
		ColourMask->B = true;
		ColourMask->A = false;
		RoughMask->R = false;
		RoughMask->G = false;
		RoughMask->B = false;
		RoughMask->A = true;
		G.Connect(Weather, TEXT(""), ColourMask, TEXT(""));
		G.Connect(Weather, TEXT(""), RoughMask, TEXT(""));
		G.Connect(ColourMask, TEXT(""), MP_BaseColor);
		G.Connect(RoughMask, TEXT(""), MP_Roughness);
	}

	/**
	 * Costruisce il grafo di M_GeoTerrain. Ritorna false se un nodo non si crea.
	 *
	 * DALLE TRANSIZIONI MORBIDE il grafo fa tre cose in piu':
	 *
	 *  1. la FOTO PRECEDENTE: un secondo "foto + strade" con i parametri
	 *     ...Previous, mescolato al primo con Fade (Custom Primitive Data 1).
	 *     Quando una tile si affina nasce con la foto del padre e sfuma verso
	 *     la propria;
	 *  2. la FORMA del padre: World Position Offset di -Delta * Morph (Custom
	 *     Primitive Data 0);
	 *  3. la LUCE del padre: la normale e' un lerp fra quella del vertice e
	 *     quella del padre (TexCoord[1].RG + TexCoord[2].R), in spazio MONDO
	 *     (Tangent Space Normal spento). Senza, la forma scivolerebbe ma il
	 *     pendio cambierebbe luce di colpo: meta' del lampo resterebbe.
	 */
	bool BuildDrapeGraph(UMaterial* Material)
	{
		// Lit, non Unlit. Unlit mostrerebbe i colori esatti dell'ortofoto senza
		// dipendere dalle luci, il che e' comodo; ma toglierebbe ogni
		// ombreggiatura, e il rilievo costruito nella Fase 5 sparirebbe
		// visivamente. Con MD_Surface la luce direzionale fa il suo lavoro.
		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_DefaultLit);
		// La normale arriva gia' in spazio mondo (punto 3 qui sopra).
		Material->bTangentSpaceNormal = false;

		FGraph G{ Material };

		UMaterialExpressionTextureCoordinate* Coordinates = G.Make<UMaterialExpressionTextureCoordinate>(-2200, 0);

		// 1. Foto e strade, attuali e precedenti, e la dissolvenza fra le due.
		UMaterialExpression* Current = G.PhotoWithRoads(Coordinates,
			TEXT("DrapeUv"), TEXT("BaseColor"), TEXT("OverlayUv"), TEXT("Overlay"), TEXT("OverlayStrength"), -1200, 0);
		UMaterialExpression* Previous = G.PhotoWithRoads(Coordinates,
			TEXT("DrapeUvPrevious"), TEXT("BaseColorPrevious"), TEXT("OverlayUvPrevious"), TEXT("OverlayPrevious"),
			TEXT("OverlayPreviousStrength"), -1200, 900);
		UMaterialExpressionScalarParameter* Fade = G.PrimitiveData(TEXT("Fade"), 1, -300, 700);
		UMaterialExpressionLinearInterpolate* Colour = G.Make<UMaterialExpressionLinearInterpolate>(0, 300);
		G.Connect(Current, TEXT(""), Colour, TEXT("A"));
		G.Connect(Previous, TEXT(""), Colour, TEXT("B"));
		G.Connect(Fade, TEXT(""), Colour, TEXT("Alpha"));
		// Il meteo: il colore passa dal suolo bagnato o innevato (MPC_GeoWeather).
		// Asciutto, la ruvidita' resta 0,5 come prima (quella di default).
		ConnectGroundWeather(G, FPin{ Colour, 0 }, FPin{}, 0.5f, 400, 300);

		// 2. La forma del padre.
		UMaterialExpressionScalarParameter* Morph = G.PrimitiveData(TEXT("Morph"), 0, -1200, 1900);
		G.Connect(G.MorphOffset(Morph, 0, 1900), TEXT(""), MP_WorldPositionOffset);

		// 3. La luce del padre.
		UMaterialExpressionTextureCoordinate* ParentXY = G.Make<UMaterialExpressionTextureCoordinate>(-1000, 2300);
		UMaterialExpressionTextureCoordinate* ParentZ = G.Make<UMaterialExpressionTextureCoordinate>(-1000, 2450);
		UMaterialExpressionComponentMask* ParentZMask = G.Make<UMaterialExpressionComponentMask>(-800, 2450);
		UMaterialExpressionAppendVector* ParentLocal = G.Make<UMaterialExpressionAppendVector>(-600, 2300);
		UMaterialExpressionTransform* ParentWorld = G.Make<UMaterialExpressionTransform>(-400, 2300);
		UMaterialExpressionVertexNormalWS* OwnNormal = G.Make<UMaterialExpressionVertexNormalWS>(-400, 2150);
		UMaterialExpressionLinearInterpolate* Blend = G.Make<UMaterialExpressionLinearInterpolate>(-200, 2200);
		UMaterialExpressionNormalize* Normal = G.Make<UMaterialExpressionNormalize>(0, 2200);
		if (!G.bOk) { return false; }

		ParentXY->CoordinateIndex = 1;
		ParentZ->CoordinateIndex = 2;
		ParentZMask->R = true;
		ParentZMask->G = false;
		ParentZMask->B = false;
		ParentZMask->A = false;
		ParentWorld->TransformSourceType = TRANSFORMSOURCE_Local;
		ParentWorld->TransformType = TRANSFORM_World;

		G.Connect(ParentZ, TEXT(""), ParentZMask, TEXT(""));
		G.Connect(ParentXY, TEXT(""), ParentLocal, TEXT("A"));
		G.Connect(ParentZMask, TEXT(""), ParentLocal, TEXT("B"));
		G.Connect(ParentLocal, TEXT(""), ParentWorld, TEXT(""));
		G.Connect(OwnNormal, TEXT(""), Blend, TEXT("A"));
		G.Connect(ParentWorld, TEXT(""), Blend, TEXT("B"));
		G.Connect(Morph, TEXT(""), Blend, TEXT("Alpha"));
		G.Connect(Blend, TEXT(""), Normal, TEXT(""));
		G.Connect(Normal, TEXT(""), MP_Normal);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

namespace
{
	const TCHAR* RoadMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoRoad");
	const TCHAR* RoadMaterialAssetName = TEXT("M_GeoRoad");

	/**
	 * M_GeoRoad, il materiale delle strade 3D: l'atlante delle superfici
	 * (Roads/RoadMesh.h) letto con le UV della mesh.
	 *
	 *     TextureCoordinate ---> TextureSampleParameter2D ("RoadAtlas") --RGB--> Base Color
	 *                                                                   \--A----> Roughness
	 *     Morph (Custom Primitive Data 0) ---> -Delta * Morph -------------------> World Position Offset
	 *
	 * Le UV fanno tutto: la U sceglie la striscia dell'atlante (asfalto,
	 * binari, cordolo...) e la attraversa da un bordo all'altro, la V scorre
	 * lungo la strada e si ripete ogni 12 m. L'ALFA dell'atlante e' la
	 * ruvidita': l'asfalto e' opaco, le rotaie e il guardrail luccicano. La
	 * prima versione aveva una ruvidita' fissa a 0,85: tutto della stessa
	 * plastica grigia, "manca il materiale".
	 *
	 * Il World Position Offset e' lo stesso del terreno: quando una tile si
	 * affina e scivola dalla forma del padre alla propria, la sua strada
	 * scivola con lei.
	 */
	bool BuildRoadGraph(UMaterial* Material)
	{
		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_DefaultLit);

		FGraph G{ Material };
		UMaterialExpressionTextureCoordinate* Coordinates = G.Make<UMaterialExpressionTextureCoordinate>(-600, 0);
		UMaterialExpressionTextureSampleParameter2D* Atlas = G.Make<UMaterialExpressionTextureSampleParameter2D>(-300, 0);
		UMaterialExpressionScalarParameter* Morph = G.PrimitiveData(TEXT("Morph"), 0, -900, 500);
		if (!G.bOk) { return false; }

		Atlas->ParameterName = TEXT("RoadAtlas");
		Atlas->SamplerType = SAMPLERTYPE_Color;

		G.Connect(Coordinates, TEXT(""), Atlas, TEXT("UVs"));
		// Il meteo: l'asfalto bagnato si scurisce e luccica, la neve lo copre.
		const int32 AtlasRgb = FindOutputByChannels(Atlas, true, true, true, false);
		const int32 AtlasAlpha = FindOutputByChannels(Atlas, false, false, false, true);
		if (AtlasRgb == INDEX_NONE || AtlasAlpha == INDEX_NONE) { return false; }
		ConnectGroundWeather(G, FPin{ Atlas, AtlasRgb }, FPin{ Atlas, AtlasAlpha }, 0.5f, 100, 0);
		G.Connect(G.MorphOffset(Morph, 0, 500), TEXT(""), MP_WorldPositionOffset);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}

	/**
	 * Crea il materiale, o lo RIFA' sul posto se esiste: si svuota il grafo e
	 * lo si ricostruisce. Cancellarlo e crearne uno nuovo lascerebbe
	 * riferimenti rotti nelle istanze dinamiche gia' create, e costringerebbe a
	 * chiudere l'editor. Ritorna false se qualcosa e' andato storto (e lo dice).
	 */
	bool CreateOrRebuildMaterial(const TCHAR* PackagePath, const TCHAR* AssetName,
	                             bool (*BuildGraph)(UMaterial*))
	{
		UMaterial* Material = LoadObject<UMaterial>(nullptr, PackagePath);
		const bool bIsNew = (Material == nullptr);

		UPackage* Package = nullptr;
		if (bIsNew)
		{
			Package = CreatePackage(PackagePath);
			if (!Package)
			{
				Report(FString::Printf(TEXT("%s: non riesco a creare il package. Fallo a mano: docs/fase6-verifica.md"),
					AssetName), FColor::Red);
				return false;
			}
			Material = NewObject<UMaterial>(Package, AssetName, RF_Public | RF_Standalone);
			if (!Material)
			{
				Report(FString::Printf(TEXT("%s: non riesco a creare il materiale."), AssetName), FColor::Red);
				return false;
			}
		}
		else
		{
			Package = Material->GetOutermost();
			UMaterialEditingLibrary::DeleteAllMaterialExpressions(Material);
			Report(FString::Printf(TEXT("%s esiste: lo rifaccio con il grafo corretto."), AssetName), FColor::Yellow);
		}

		if (!BuildGraph(Material))
		{
			Report(FString::Printf(TEXT("%s: creazione dei nodi fallita."), AssetName), FColor::Red);
			return false;
		}

		if (!SaveAssetPackage(Package, Material, bIsNew, PackagePath))
		{
			Report(FString::Printf(TEXT("%s costruito ma NON salvato: salvalo tu dal Content Browser."), AssetName),
				FColor::Yellow);
			return false;
		}

		// NOTA UE: il formato di Printf DEVE essere un letterale TEXT("..."):
		// da UE 5.5 lo si controlla in compilazione, e un "a ? TEXT(x) :
		// TEXT(y)" non compila (C2664). Due chiamate, una per caso.
		if (bIsNew) { Report(FString::Printf(TEXT("%s creato in /GeoWorld/Materials."), AssetName)); }
		else { Report(FString::Printf(TEXT("%s rifatto."), AssetName)); }
		return true;
	}
}

// =============================================================================
//  L'ACQUA (FASE 9): MPC_GeoWater, T_GeoWaterDefault, M_GeoWater
// =============================================================================
namespace
{
	const TCHAR* WaterMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoWater");
	const TCHAR* WaterMaterialAssetName = TEXT("M_GeoWater");
	const TCHAR* WaveCollectionPackagePath = TEXT("/GeoWorld/Materials/MPC_GeoWater");
	const TCHAR* WaveCollectionAssetName = TEXT("MPC_GeoWater");
	const TCHAR* WaterDefaultTexturePackagePath = TEXT("/GeoWorld/Materials/T_GeoWaterDefault");
	const TCHAR* WaterDefaultTextureAssetName = TEXT("T_GeoWaterDefault");

	/** Quante onde di Gerstner: lo stesso numero di Water::GerstnerWaveCount (WaveSpectrum.h). */
	constexpr int32 WaterWaveCount = 6;

	/**
	 * La collezione dei parametri delle onde. Il subsystem dell'acqua la
	 * scrive una volta per frame (UGeoWaterSubsystem::UpdateWaves), tutti i
	 * materiali dell'acqua la leggono: una scrittura per il mondo, non una
	 * per tile.
	 *
	 *   Wave{i}A = (direzione nord, direzione est, numero d'onda k, fase)
	 *   Wave{i}B = (ampiezza m, ripidita' Q, lunghezza d'onda m, 0)
	 *   WaterWind   = (verso nord, verso est, velocita' m/s, schiuma 0..1)
	 *   WaterDetail = (scorrimento delle due normali di dettaglio)
	 *   WaterFlow   = (fase A, fase B, ciclo in secondi, 0) della corrente
	 *
	 * Se esiste gia' si AGGIUNGONO solo i parametri mancanti: quelli che ci
	 * sono tengono il loro Id, e i materiali che li usano restano collegati.
	 */
	UMaterialParameterCollection* CreateOrUpdateWaveCollection()
	{
		TArray<TPair<FName, FLinearColor>> Wanted;
		for (int32 Index = 0; Index < WaterWaveCount; ++Index)
		{
			// Valori di riposo: onde ferme, ampiezza zero (mare piatto finche'
			// il subsystem non scrive).
			Wanted.Emplace(FName(*FString::Printf(TEXT("Wave%dA"), Index)), FLinearColor(1.0f, 0.0f, 0.1f, 0.0f));
			Wanted.Emplace(FName(*FString::Printf(TEXT("Wave%dB"), Index)), FLinearColor(0.0f, 0.0f, 60.0f, 0.0f));
		}
		Wanted.Emplace(FName(TEXT("WaterWind")), FLinearColor(1.0f, 0.0f, 5.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("WaterDetail")), FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		Wanted.Emplace(FName(TEXT("WaterFlow")), FLinearColor(0.0f, 0.5f, 4.0f, 0.0f));
		return CreateOrUpdateCollection(WaveCollectionPackagePath, WaveCollectionAssetName, Wanted);
	}

	/**
	 * Una texture di DATI di 4x4 pixel tutti uguali, LINEARI (non sRGB): il
	 * valore di riposo dei parametri texture che leggono numeri. Il
	 * campionatore "Linear Color" esige una texture lineare anche come
	 * default, e quella di default del motore e' sRGB (il materiale non
	 * compilerebbe). A runtime ognuno riceve le sue texture vere.
	 */
	UTexture2D* CreateOrLoadFlatDataTexture(const TCHAR* PackagePath, const TCHAR* AssetName, uint8 B, uint8 G, uint8 R, uint8 A)
	{
		UTexture2D* Texture = LoadObject<UTexture2D>(nullptr,
			*FString::Printf(TEXT("%s.%s"), PackagePath, AssetName), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (Texture) { return Texture; }

		UPackage* Package = CreatePackage(PackagePath);
		if (!Package) { Report(FString::Printf(TEXT("%s: non riesco a creare il package."), AssetName), FColor::Red); return nullptr; }
		Texture = NewObject<UTexture2D>(Package, AssetName, RF_Public | RF_Standalone);
		if (!Texture) { Report(FString::Printf(TEXT("%s: non riesco a crearla."), AssetName), FColor::Red); return nullptr; }

		constexpr int32 Side = 4;
		TArray<uint8> Pixels;
		Pixels.Reserve(Side * Side * 4);
		for (int32 Index = 0; Index < Side * Side; ++Index)
		{
			Pixels.Add(B);
			Pixels.Add(G);
			Pixels.Add(R);
			Pixels.Add(A);
		}
		Texture->Source.Init(Side, Side, 1, 1, TSF_BGRA8, Pixels.GetData());
		Texture->SRGB = false;
		// Non compressa: i dati restano quelli scritti, byte per byte.
		Texture->CompressionSettings = TC_VectorDisplacementmap;
		Texture->MipGenSettings = TMGS_NoMipmaps;
		Texture->VirtualTextureStreaming = false;
		Texture->PostEditChange();

		if (!SaveAssetPackage(Package, Texture, /*bIsNew=*/true, PackagePath))
		{
			Report(FString::Printf(TEXT("%s creata ma NON salvata: salvala tu dal Content Browser."), AssetName), FColor::Yellow);
		}
		else
		{
			Report(FString::Printf(TEXT("%s creata in /GeoWorld/Materials."), AssetName));
		}
		return Texture;
	}

	/**
	 * T_GeoWaterDefault, il riposo dei parametri texture di M_GeoWater. BGRA =
	 * (255, 128, 128, 128): come normale e' "piatta", come raster d'acqua e'
	 * "sulla riva, onde a meta'".
	 */
	UTexture2D* CreateOrLoadWaterDefaultTexture()
	{
		return CreateOrLoadFlatDataTexture(WaterDefaultTexturePackagePath, WaterDefaultTextureAssetName, 255, 128, 128, 128);
	}


	// -------------------------------------------------------------------------
	//  L'HLSL dei due nodi Custom. E' lo stesso conto di WaveSpectrum.h
	//  (FWaveField::Displacement), che e' provato nei test: se cambi uno,
	//  cambia l'altro.
	//
	//  Il raster della tile (WaterMesh.h, BuildWaterRasterPixels):
	//    R = distanza dalla riva: 128 + 8 * pixel (positiva in acqua)
	//    G = esposizione alle onde (1 mare aperto, ~0 canale)
	//    B = corrente verso est,  centesimi di m/s + 128
	//    A = corrente verso sud,  centesimi di m/s + 128
	//  Le coordinate: X del mondo = nord, Y = est, in unita' Unreal.
	// -------------------------------------------------------------------------

	/** World Position Offset: le onde di Gerstner sulla geometria. */
	const TCHAR* WaterVertexCode = TEXT(R"HLSL(
// Coordinate in metri: x = nord, y = est.
float2 Ground = Pos.xy / UuPerMetre;
float shoreMetres = (Raster.r * 255.0 - 128.0) / 8.0 * MetresPerPixel;
// Le onde muoiono negli ultimi 15 m prima della riva.
float exposure = Raster.g * saturate(shoreMetres / 15.0);
float4 WA[6] = { A0, A1, A2, A3, A4, A5 };
float4 WB[6] = { B0, B1, B2, B3, B4, B5 };
float3 Offset = 0;
for (int i = 0; i < 6; i++)
{
	// Un'onda piu' corta di 8 celle della mesh non si puo' disegnare con la
	// geometria (sarebbe aliasing): resta solo nella luce (nodo dei pixel).
	float keep = saturate(WB[i].z / (4.0 * CellMetres) - 1.0);
	float amplitude = WB[i].x * exposure * keep;
	float theta = WA[i].z * dot(WA[i].xy, Ground) + WA[i].w;
	float s, c;
	sincos(theta, s, c);
	Offset.xy += WB[i].y * amplitude * WA[i].xy * c;
	Offset.z += amplitude * s;
}
return Offset * UuPerMetre;
)HLSL");

	/** Pixel: la normale (xyz, nello spazio del mondo) e la schiuma (w). */
	const TCHAR* WaterPixelCode = TEXT(R"HLSL(
float2 Ground = Pos.xy / UuPerMetre;
// Quanti metri copre un pixel dello schermo, di piu' a sguardo radente.
// (Da profondita' e angolo, non con ddx: questo codice deve compilare anche
// negli shader dove le derivate non esistono.)
float footprint = max(Depth / UuPerMetre * 0.0015 / max(abs(ToCamera.z), 0.08), 0.001);

float shoreMetres = (Raster.r * 255.0 - 128.0) / 8.0 * MetresPerPixel;
float exposure = Raster.g * saturate(shoreMetres / 15.0);
// La corrente in m/s, (nord, est).
float2 flow = float2(128.0 - Raster.a * 255.0, Raster.b * 255.0 - 128.0) * 0.01;

// 1. Le onde di Gerstner, TUTTE: anche quelle troppo corte per la geometria
//    vivono nella luce. Si spengono solo quando sono lunghe pochi pixel.
float4 WA[6] = { A0, A1, A2, A3, A4, A5 };
float4 WB[6] = { B0, B1, B2, B3, B4, B5 };
float2 slope = 0;
float crest = 0;
float crestMax = 0;
for (int i = 0; i < 6; i++)
{
	float aa = saturate(WB[i].z / (6.0 * footprint) - 1.0);
	float ka = WA[i].z * WB[i].x * exposure * aa;
	float theta = WA[i].z * dot(WA[i].xy, Ground) + WA[i].w;
	float s, c;
	sincos(theta, s, c);
	slope += WA[i].xy * ka * c;
	crest += WB[i].y * ka * s;
	crestMax += WB[i].y * ka;
}
// Normale di Gerstner (GPU Gems 1, cap. 1), come pendenza: n.xy / n.z.
float2 gerstner = -slope / max(1.0 - crest, 0.2);

// 2. L'increspatura: due normali di dettaglio (lato 9 m e 31 m) che scorrono
//    col vento. Sui fiumi la prima scorre anche con la corrente, a due fasi
//    sfalsate di mezzo ciclo: quando una ricomincia ha peso zero.
float2 uvFine = Ground / 9.0 + Detail.xy;
float2 shiftA = flow * (Flow.x * Flow.z) / 9.0;
float2 shiftB = flow * (Flow.y * Flow.z) / 9.0;
float phaseB = abs(1.0 - 2.0 * Flow.x);
float3 fineA = Texture2DSample(NormalTex, NormalTexSampler, uvFine - shiftA).rgb * 2.0 - 1.0;
float3 fineB = Texture2DSample(NormalTex, NormalTexSampler, uvFine - shiftB).rgb * 2.0 - 1.0;
float3 fine = lerp(fineA, fineB, phaseB);
float3 coarse = Texture2DSample(NormalTex, NormalTexSampler, Ground / 31.0 + Detail.zw).rgb * 2.0 - 1.0;
float strength = (0.25 + 0.35 * saturate(Wind.z / 12.0)) * lerp(0.6, 1.0, saturate(Raster.g * 2.0));
float2 ripple = 0.6 * fine.xy / max(fine.z, 0.3) + 0.4 * coarse.xy / max(coarse.z, 0.3);
float3 SurfaceNormal = normalize(float3(gerstner + strength * ripple, 1.0));

// 3. La schiuma: lungo la riva (di piu' col vento e con la corrente) e sulle
//    creste, quando il vento le rompe.
float shoreFoam = saturate(1.0 - shoreMetres / 6.0)
                * (0.15 + 0.85 * exposure * saturate(Wind.z / 8.0) + 0.3 * saturate(length(flow)));
// Le creste si misurano come frazione del massimo (tutte le onde in cima
// insieme): la somma di Q k A di un mare vero e' piccola, circa 0,15.
float crestFoam = saturate((crest / max(crestMax, 0.0001) - 0.6) * 2.5) * Wind.w * saturate(exposure * 2.0);
float foamA = Texture2DSample(FoamTex, FoamTexSampler, uvFine - shiftA).r;
float foamB = Texture2DSample(FoamTex, FoamTexSampler, uvFine - shiftB).r;
float foam = saturate((shoreFoam + crestFoam) * lerp(foamA, foamB, phaseB) * 1.6);
return float4(SurfaceNormal, foam);
)HLSL");

	/**
	 * M_GeoWater. Ritorna false se un nodo non si crea.
	 *
	 * SHADING MODEL "SINGLE LAYER WATER". E' il modello d'acqua del motore:
	 * il colore dell'acqua non e' un BaseColor ma viene dalla luce che
	 * attraversa uno spessore d'acqua, con un coefficiente di ASSORBIMENTO e
	 * uno di DIFFUSIONE per canale (per metro). L'acqua bassa e' trasparente
	 * e mostra il fondale (il terreno scavato), quella profonda diventa blu
	 * o verde da sola, senza dipingerla. Il BaseColor resta per la schiuma.
	 *
	 * MASKED con il raster R come maschera: la riva e' dove la distanza dalla
	 * riva passa per zero, con la risoluzione del raster (256 pixel per
	 * tile), non con quella della mesh.
	 *
	 *   WorldPosition (senza offset) --+
	 *   raster (mip 0, nel vertice) ---+--> Custom "Onde" ------------------> World Position Offset
	 *   MPC_GeoWater Wave0A..Wave5B ---+
	 *
	 *   WorldPosition, raster, MPC, ---+--> Custom "Superficie" --xyz------> Normal (spazio mondo)
	 *   normale e schiuma (texture),   |                         \--w (schiuma)--> BaseColor, Roughness,
	 *   profondita', verso la camera --+                                          ColorScaleBehindWater
	 *   raster.R -----------------------------------------------------------> Opacity Mask
	 *   raster.G (1 = mare) --> lerp(acqua di mare, acqua interna) ---------> Assorbimento, Diffusione
	 */
	bool BuildWaterGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WaveCollectionPackagePath, WaveCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		UTexture2D* DefaultTexture = LoadObject<UTexture2D>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WaterDefaultTexturePackagePath, WaterDefaultTextureAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection || !DefaultTexture)
		{
			Report(TEXT("M_GeoWater: mancano MPC_GeoWater o T_GeoWaterDefault."), FColor::Red);
			return false;
		}

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_SingleLayerWater);
		Material->BlendMode = BLEND_Masked;
		Material->OpacityMaskClipValue = 0.5f;
		// La normale esce gia' in spazio mondo dal nodo Custom.
		Material->bTangentSpaceNormal = false;

		FGraph G{ Material };

		// --- Il raster della tile: le stesse uv per il vertice e per il pixel.
		UMaterialExpressionTextureCoordinate* Coordinates = G.Make<UMaterialExpressionTextureCoordinate>(-2600, -400);
		UMaterialExpressionVectorParameter* Window = G.Make<UMaterialExpressionVectorParameter>(-2600, -250);
		UMaterialExpressionComponentMask* OffsetMask = G.Make<UMaterialExpressionComponentMask>(-2350, -250);
		UMaterialExpressionMultiply* Scale = G.Make<UMaterialExpressionMultiply>(-2350, -400);
		UMaterialExpressionAdd* Uv = G.Make<UMaterialExpressionAdd>(-2150, -400);
		UMaterialExpressionTextureSampleParameter2D* RasterPixel = G.Make<UMaterialExpressionTextureSampleParameter2D>(-1900, -400);
		UMaterialExpressionTextureSampleParameter2D* RasterVertex = G.Make<UMaterialExpressionTextureSampleParameter2D>(-1900, -1100);
		if (!G.bOk) { return false; }

		Window->ParameterName = TEXT("WaterUv");
		Window->DefaultValue = FLinearColor(0.0f, 0.0f, 1.0f, 1.0f);
		OffsetMask->R = true;
		OffsetMask->G = true;
		OffsetMask->B = false;
		OffsetMask->A = false;
		G.Connect(Coordinates, TEXT(""), Scale, TEXT("A"));
		G.Connect(Window, TEXT("B"), Scale, TEXT("B"));
		G.Connect(Window, TEXT(""), OffsetMask, TEXT(""));
		G.Connect(Scale, TEXT(""), Uv, TEXT("A"));
		G.Connect(OffsetMask, TEXT(""), Uv, TEXT("B"));

		for (UMaterialExpressionTextureSampleParameter2D* Sampler : { RasterPixel, RasterVertex })
		{
			Sampler->ParameterName = TEXT("WaterRaster");
			Sampler->Texture = DefaultTexture;
			// DATI, non colori: Linear Color (la texture e' creata senza sRGB).
			Sampler->SamplerType = SAMPLERTYPE_LinearColor;
			G.Connect(Uv, TEXT(""), Sampler, TEXT("UVs"));
		}
		// Nel vertice non ci sono derivate per scegliere la mip: la 0, esplicita.
		RasterVertex->MipValueMode = TMVM_MipLevel;
		RasterVertex->ConstMipValue = 0;

		// L'uscita RGBA dei campionatori; se il motore non l'avesse, RGB + A.
		auto Rgba = [&G](UMaterialExpressionTextureSampleParameter2D* Sampler, int32 X, int32 Y) -> FPin
		{
			const int32 Full = FindOutputByChannels(Sampler, true, true, true, true);
			if (Full != INDEX_NONE) { return FPin{ Sampler, Full }; }
			const int32 Rgb = FindOutputByChannels(Sampler, true, true, true, false);
			const int32 Alpha = FindOutputByChannels(Sampler, false, false, false, true);
			UMaterialExpressionAppendVector* Append = G.Make<UMaterialExpressionAppendVector>(X, Y);
			if (!Append || Rgb == INDEX_NONE || Alpha == INDEX_NONE) { G.bOk = false; return FPin{}; }
			Append->A.Connect(Rgb, Sampler);
			Append->B.Connect(Alpha, Sampler);
			return FPin{ Append, 0 };
		};
		const FPin RasterPixelRgba = Rgba(RasterPixel, -1650, -300);
		const FPin RasterVertexRgba = Rgba(RasterVertex, -1650, -1000);

		// --- La posizione: SENZA il World Position Offset, cioe' il punto della
		// superficie a riposo. Nel pixel serve quello: la normale di Gerstner e'
		// funzione del punto a riposo, non di quello spostato.
		UMaterialExpressionWorldPosition* Position = G.Make<UMaterialExpressionWorldPosition>(-1900, -1300);
		UMaterialExpressionConstant* UuPerMetre = G.Make<UMaterialExpressionConstant>(-1900, -1450);
		UMaterialExpressionScalarParameter* MetresPerPixel = G.Make<UMaterialExpressionScalarParameter>(-1900, -1550);
		UMaterialExpressionScalarParameter* CellMetres = G.Make<UMaterialExpressionScalarParameter>(-1900, -1650);
		UMaterialExpressionPixelDepth* Depth = G.Make<UMaterialExpressionPixelDepth>(-1900, 100);
		UMaterialExpressionCameraVectorWS* ToCamera = G.Make<UMaterialExpressionCameraVectorWS>(-1900, 200);
		UMaterialExpressionTextureObjectParameter* NormalTexture = G.Make<UMaterialExpressionTextureObjectParameter>(-1900, 300);
		UMaterialExpressionTextureObjectParameter* FoamTexture = G.Make<UMaterialExpressionTextureObjectParameter>(-1900, 500);
		if (!G.bOk) { return false; }

		Position->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		UuPerMetre->R = static_cast<float>(GeoWorld::Units::MetersToUu);
		MetresPerPixel->ParameterName = TEXT("WaterMetresPerPixel");
		MetresPerPixel->DefaultValue = 10.0f;
		CellMetres->ParameterName = TEXT("WaterCellMetres");
		CellMetres->DefaultValue = 20.0f;
		NormalTexture->ParameterName = TEXT("WaterNormal");
		FoamTexture->ParameterName = TEXT("WaterFoam");
		for (UMaterialExpressionTextureObjectParameter* Texture : { NormalTexture, FoamTexture })
		{
			Texture->Texture = DefaultTexture;
			Texture->SamplerType = SAMPLERTYPE_LinearColor;
		}

		// --- I parametri della collezione.
		FPin WaveA[WaterWaveCount], WaveB[WaterWaveCount];
		for (int32 Index = 0; Index < WaterWaveCount; ++Index)
		{
			WaveA[Index] = CollectionParameter(G, Collection, FString::Printf(TEXT("Wave%dA"), Index), -1400, -1700 + Index * 90);
			WaveB[Index] = CollectionParameter(G, Collection, FString::Printf(TEXT("Wave%dB"), Index), -1400, -1150 + Index * 90);
		}
		const FPin Wind = CollectionParameter(G, Collection, TEXT("WaterWind"), -1400, -500);
		const FPin Detail = CollectionParameter(G, Collection, TEXT("WaterDetail"), -1400, -400);
		const FPin Flow = CollectionParameter(G, Collection, TEXT("WaterFlow"), -1400, -300);
		if (!G.bOk) { return false; }

		// ------------------------------------------------------------------
		//  NOTA UE: la posizione nel mondo e' in "Large World Coordinates"
		//  (una coppia di float, per i mondi grandi). Il nodo Custom non la
		//  vuole: a seconda della versione del motore la riceverebbe come un
		//  tipo LWC, e "P.xy" non compilerebbe. TruncateLWC la porta a un float
		//  normale. Qui il float basta: il rebase tiene il mondo vicino
		//  all'origine (entro poche decine di km, cioe' millimetri di errore).
		//
		//  Il nodo si cerca PER NOME a runtime invece di includerne l'header:
		//  se in questa versione non ci fosse, il file compila lo stesso e la
		//  posizione va al Custom cosi' com'e' (e l'Output Log lo dice).
		// ------------------------------------------------------------------
		FPin PositionPin{ Position, 0 };
		if (UClass* TruncateClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionTruncateLWC")))
		{
			UMaterialExpression* Truncate = UMaterialEditingLibrary::CreateMaterialExpression(
				Material, TruncateClass, -1650, -1300);
			if (Truncate && UMaterialEditingLibrary::ConnectMaterialExpressions(Position, TEXT(""), Truncate, TEXT("")))
			{
				PositionPin = FPin{ Truncate, 0 };
			}
		}
		if (PositionPin.Node == Position)
		{
			UE_LOG(LogGeoWorld, Warning, TEXT("M_GeoWater: nodo TruncateLWC non disponibile, la posizione va al Custom com'e'."));
		}
		const FPin UuPerMetrePin{ UuPerMetre, 0 };
		const FPin MetresPerPixelPin{ MetresPerPixel, 0 };

		TArray<FNamedPin> VertexInputs;
		TArray<FNamedPin> PixelInputs;
		VertexInputs.Add(FNamedPin{ TEXT("Pos"), PositionPin });
		VertexInputs.Add(FNamedPin{ TEXT("Raster"), RasterVertexRgba });
		PixelInputs.Add(FNamedPin{ TEXT("Pos"), PositionPin });
		PixelInputs.Add(FNamedPin{ TEXT("Raster"), RasterPixelRgba });
		static const TCHAR* WaveANames[WaterWaveCount] = { TEXT("A0"), TEXT("A1"), TEXT("A2"), TEXT("A3"), TEXT("A4"), TEXT("A5") };
		static const TCHAR* WaveBNames[WaterWaveCount] = { TEXT("B0"), TEXT("B1"), TEXT("B2"), TEXT("B3"), TEXT("B4"), TEXT("B5") };
		for (int32 Index = 0; Index < WaterWaveCount; ++Index)
		{
			VertexInputs.Add(FNamedPin{ WaveANames[Index], WaveA[Index] });
			PixelInputs.Add(FNamedPin{ WaveANames[Index], WaveA[Index] });
		}
		for (int32 Index = 0; Index < WaterWaveCount; ++Index)
		{
			VertexInputs.Add(FNamedPin{ WaveBNames[Index], WaveB[Index] });
			PixelInputs.Add(FNamedPin{ WaveBNames[Index], WaveB[Index] });
		}
		VertexInputs.Add(FNamedPin{ TEXT("MetresPerPixel"), MetresPerPixelPin });
		VertexInputs.Add(FNamedPin{ TEXT("CellMetres"), FPin{ CellMetres, 0 } });
		VertexInputs.Add(FNamedPin{ TEXT("UuPerMetre"), UuPerMetrePin });
		PixelInputs.Add(FNamedPin{ TEXT("Wind"), Wind });
		PixelInputs.Add(FNamedPin{ TEXT("Detail"), Detail });
		PixelInputs.Add(FNamedPin{ TEXT("Flow"), Flow });
		PixelInputs.Add(FNamedPin{ TEXT("MetresPerPixel"), MetresPerPixelPin });
		PixelInputs.Add(FNamedPin{ TEXT("UuPerMetre"), UuPerMetrePin });
		PixelInputs.Add(FNamedPin{ TEXT("Depth"), FPin{ Depth, 0 } });
		PixelInputs.Add(FNamedPin{ TEXT("ToCamera"), FPin{ ToCamera, 0 } });
		PixelInputs.Add(FNamedPin{ TEXT("NormalTex"), FPin{ NormalTexture, 0 } });
		PixelInputs.Add(FNamedPin{ TEXT("FoamTex"), FPin{ FoamTexture, 0 } });

		UMaterialExpressionCustom* Waves = MakeCustom(G, TEXT("Onde di Gerstner (WPO)"), WaterVertexCode,
			CMOT_Float3, VertexInputs, -900, -1200);
		UMaterialExpressionCustom* Surface = MakeCustom(G, TEXT("Superficie: normale e schiuma"), WaterPixelCode,
			CMOT_Float4, PixelInputs, -900, -200);
		if (!G.bOk) { return false; }

		G.Connect(Waves, TEXT(""), MP_WorldPositionOffset);

		// --- Normale e schiuma.
		UMaterialExpressionComponentMask* NormalMask = G.Make<UMaterialExpressionComponentMask>(-500, -300);
		UMaterialExpressionComponentMask* FoamMask = G.Make<UMaterialExpressionComponentMask>(-500, -100);
		UMaterialExpressionMultiply* FoamColour = G.Make<UMaterialExpressionMultiply>(-250, -150);
		UMaterialExpressionLinearInterpolate* Roughness = G.Make<UMaterialExpressionLinearInterpolate>(-250, 0);
		UMaterialExpressionOneMinus* BehindWater = G.Make<UMaterialExpressionOneMinus>(-250, 150);
		UMaterialExpressionComponentMask* OpacityMask = G.Make<UMaterialExpressionComponentMask>(-500, 300);
		if (!G.bOk) { return false; }

		NormalMask->R = true;
		NormalMask->G = true;
		NormalMask->B = true;
		NormalMask->A = false;
		FoamMask->R = false;
		FoamMask->G = false;
		FoamMask->B = false;
		FoamMask->A = true;
		OpacityMask->R = true;
		OpacityMask->G = false;
		OpacityMask->B = false;
		OpacityMask->A = false;
		// Il BaseColor di Single Layer Water e' quello della SUPERFICIE: nero
		// per l'acqua (il colore lo fa la luce dentro l'acqua), bianco per la
		// schiuma.
		FoamColour->ConstB = 0.85f;
		Roughness->ConstA = 0.03f;
		Roughness->ConstB = 0.55f;

		G.Connect(Surface, TEXT(""), NormalMask, TEXT(""));
		G.Connect(Surface, TEXT(""), FoamMask, TEXT(""));
		G.Connect(NormalMask, TEXT(""), MP_Normal);
		G.Connect(FoamMask, TEXT(""), FoamColour, TEXT("A"));
		G.Connect(FoamColour, TEXT(""), MP_BaseColor);
		G.Connect(FoamMask, TEXT(""), Roughness, TEXT("Alpha"));
		G.Connect(Roughness, TEXT(""), MP_Roughness);
		G.Connect(FoamMask, TEXT(""), BehindWater, TEXT(""));
		OpacityMask->Input.Connect(RasterPixelRgba.Output, RasterPixelRgba.Node);
		G.Connect(OpacityMask, TEXT(""), MP_OpacityMask);

		// --- L'acqua come mezzo: mare limpido, acque interne piu' verdi e torbide.
		// Coefficienti per metro (R, G, B). Il rosso si assorbe in pochi metri:
		// e' per questo che l'acqua profonda e' blu.
		UMaterialExpressionVectorParameter* AbsorptionSea = G.Make<UMaterialExpressionVectorParameter>(-700, 500);
		UMaterialExpressionVectorParameter* AbsorptionInland = G.Make<UMaterialExpressionVectorParameter>(-700, 650);
		UMaterialExpressionVectorParameter* ScatteringSea = G.Make<UMaterialExpressionVectorParameter>(-700, 800);
		UMaterialExpressionVectorParameter* ScatteringInland = G.Make<UMaterialExpressionVectorParameter>(-700, 950);
		UMaterialExpressionComponentMask* Exposure = G.Make<UMaterialExpressionComponentMask>(-700, 1100);
		UMaterialExpressionOneMinus* Inland = G.Make<UMaterialExpressionOneMinus>(-500, 1100);
		UMaterialExpressionLinearInterpolate* Absorption = G.Make<UMaterialExpressionLinearInterpolate>(-250, 550);
		UMaterialExpressionLinearInterpolate* Scattering = G.Make<UMaterialExpressionLinearInterpolate>(-250, 850);
		UMaterialExpressionConstant* PhaseG = G.Make<UMaterialExpressionConstant>(-250, 1000);
		UMaterialExpressionSingleLayerWaterMaterialOutput* WaterOutput =
			G.Make<UMaterialExpressionSingleLayerWaterMaterialOutput>(100, 700);
		if (!G.bOk) { return false; }

		AbsorptionSea->ParameterName = TEXT("WaterAbsorptionSea");
		AbsorptionSea->DefaultValue = FLinearColor(0.35f, 0.06f, 0.025f, 0.0f);
		AbsorptionInland->ParameterName = TEXT("WaterAbsorptionInland");
		AbsorptionInland->DefaultValue = FLinearColor(0.40f, 0.16f, 0.30f, 0.0f);
		ScatteringSea->ParameterName = TEXT("WaterScatteringSea");
		ScatteringSea->DefaultValue = FLinearColor(0.008f, 0.025f, 0.035f, 0.0f);
		ScatteringInland->ParameterName = TEXT("WaterScatteringInland");
		ScatteringInland->DefaultValue = FLinearColor(0.05f, 0.07f, 0.05f, 0.0f);
		Exposure->R = false;
		Exposure->G = true;
		Exposure->B = false;
		Exposure->A = false;
		PhaseG->R = 0.1f;

		// raster.G = esposizione alle onde: 1 il mare, 0,35 la laguna, da 0,12
		// a 0,8 i laghi (i grandi sono limpidi come il mare), quasi 0 fiumi e
		// canali. Lo stesso numero sceglie quanto l'acqua e' "interna".
		Exposure->Input.Connect(RasterPixelRgba.Output, RasterPixelRgba.Node);
		G.Connect(Exposure, TEXT(""), Inland, TEXT(""));
		G.Connect(AbsorptionSea, TEXT(""), Absorption, TEXT("A"));
		G.Connect(AbsorptionInland, TEXT(""), Absorption, TEXT("B"));
		G.Connect(Inland, TEXT(""), Absorption, TEXT("Alpha"));
		G.Connect(ScatteringSea, TEXT(""), Scattering, TEXT("A"));
		G.Connect(ScatteringInland, TEXT(""), Scattering, TEXT("B"));
		G.Connect(Inland, TEXT(""), Scattering, TEXT("Alpha"));

		// L'uscita speciale di Single Layer Water: i suoi ingressi si collegano
		// per membro, non per nome del pin.
		WaterOutput->AbsorptionCoefficients.Connect(0, Absorption);
		WaterOutput->ScatteringCoefficients.Connect(0, Scattering);
		WaterOutput->PhaseG.Connect(0, PhaseG);
		// Dove c'e' schiuma non si vede attraverso.
		WaterOutput->ColorScaleBehindWater.Connect(0, BehindWater);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// =============================================================================
//  IL METEO: M_GeoPrecipitation (pioggia, neve, grandine)
// =============================================================================
namespace
{
	const TCHAR* PrecipitationMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoPrecipitation");
	const TCHAR* PrecipitationMaterialAssetName = TEXT("M_GeoPrecipitation");

	// -------------------------------------------------------------------------
	//  Le particelle (Weather/Precipitation.h, FPrecipitationParticles): la
	//  mesh e' fatta di quadrati DEGENERI, 4 vertici nello stesso punto della
	//  scatola attorno alla camera (il componente sta sulla camera, in metri:
	//  scala 100). Qui il vertice li riduce alla scatola dopo lo spostamento
	//  del loro tipo e li apre: le gocce in una scia lungo la velocita', i
	//  fiocchi e i chicchi in un quadratino rivolto alla camera. Una particella
	//  che non si vede (densita') resta un punto: zero pixel.
	//
	//  Seeds.x decide se si vede, Seeds.y di che tipo e' (con la miscela).
	//  Gli assi del mondo: X = nord, Y = est, Z = su.
	// -------------------------------------------------------------------------
	const TCHAR* PrecipitationVertexCode = TEXT(R"HLSL(
float isHail = step(Seeds.y + 0.000001, Mix.z);
float isSnow = (1.0 - isHail) * step(Seeds.y + 0.000001, Mix.z + Mix.y);
float isRain = 1.0 - isHail - isSnow;
float4 Layer = isRain * Rain + isSnow * Snow + isHail * Hail;
float4 Vel = isRain * RainVel + isSnow * SnowVel + isHail * HailVel;
float visible = step(Seeds.x, Layer.w);

// Il posto nella scatola dopo lo spostamento: ferme nel mondo, cadono.
float3 p = Local + Layer.xyz;
p -= Box.xyz * floor(p / Box.xyz + 0.5);
// I fiocchi ondeggiano, ognuno con il suo passo.
p.xy += isSnow * 0.25 * float2(sin(Clock * (1.1 + Seeds.x) + Seeds.y * 37.0), cos(Clock * (0.9 + Seeds.y) + Seeds.x * 23.0));

float dist = max(length(p), 0.05);
float3 toCam = -p / dist;
// Le gocce: una scia lungo la velocita'. I fiocchi e i chicchi: rivolti alla camera.
float3 along = Vel.xyz / max(length(Vel.xyz), 0.001);
float3 sideRain = cross(along, toCam);
sideRain = length(sideRain) > 0.001 ? normalize(sideRain) : float3(0.0, 1.0, 0.0);
float3 sideFlat = cross(float3(0.0, 0.0, 1.0), toCam);
sideFlat = length(sideFlat) > 0.001 ? normalize(sideFlat) : float3(0.0, 1.0, 0.0);
float3 upFlat = cross(toCam, sideFlat);
float3 axisA = isRain * along + (1.0 - isRain) * upFlat;
float3 axisB = isRain * sideRain + (1.0 - isRain) * sideFlat;
// Mai piu' sottili di circa un pixel: da lontano restano visibili.
float pixel = dist * 0.0012;
float width = isRain * max(0.0015, pixel) + (1.0 - isRain) * max(Vel.w * (0.7 + 0.6 * Seeds.x), pixel);
float height = isRain * max(Vel.w, 4.0 * pixel) + (1.0 - isRain) * width;
float2 c = Corner * 2.0 - 1.0;
float3 finalPos = (p + 0.5 * c.x * width * axisB + 0.5 * c.y * height * axisA) * visible;
return (finalPos - Local) * UuPerMetre;
)HLSL");

	/** Il pixel: la forma della particella e la sua trasparenza (colore, opacita'). */
	const TCHAR* PrecipitationPixelCode = TEXT(R"HLSL(
float isHail = step(Seeds.y + 0.000001, Mix.z);
float isSnow = (1.0 - isHail) * step(Seeds.y + 0.000001, Mix.z + Mix.y);
float isRain = 1.0 - isHail - isSnow;
float2 c = Corner * 2.0 - 1.0;
float r2 = dot(c, c);
// Goccia: piu' chiara al centro della scia, svanisce ai lati e alle estremita'.
float streak = saturate(1.0 - c.x * c.x) * saturate(1.0 - c.y * c.y);
// Fiocco: un disco morbido. Chicco: un disco netto.
float flake = saturate(1.0 - r2);
float stone = saturate((1.0 - sqrt(r2)) * 4.0);
float shape = isRain * streak * 0.35 + isSnow * flake * 0.85 + isHail * stone * 0.9;
// Svaniscono vicinissimo (non accecano) e verso il bordo della scatola, dove
// una particella esce da una parte e rientra dall'altra.
float d = Depth / UuPerMetre;
float halfBox = 0.5 * min(min(Box.x, Box.y), Box.z);
float fade = saturate((d - 0.3) / 0.7) * saturate((halfBox - d) / (0.3 * halfBox));
float3 colour = isRain * float3(0.70, 0.74, 0.80) + isSnow * float3(0.95, 0.96, 0.98) + isHail * float3(0.92, 0.94, 0.97);
return float4(colour * Box.w, shape * fade);
)HLSL");

	/**
	 * M_GeoPrecipitation: Unlit, Translucent, due facce. Ritorna false se un
	 * nodo non si crea.
	 *
	 *   WorldPosition (senza offset) -> TransformPosition mondo->locale -+
	 *   TexCoord 0 (angolo), TexCoord 1 (semi), Time, MPC_GeoWeather ----+--> Custom "Particelle (WPO)" --> World Position Offset
	 *   TexCoord 0, TexCoord 1, PixelDepth, MPC_GeoWeather --------------+--> Custom "Particelle (colore)"
	 *                                                                          \--rgb--> Emissive  \--a--> Opacity
	 */
	bool BuildPrecipitationGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherCollectionPackagePath, WeatherCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection)
		{
			Report(TEXT("M_GeoPrecipitation: manca MPC_GeoWeather."), FColor::Red);
			return false;
		}

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_Unlit);
		Material->BlendMode = BLEND_Translucent;
		Material->TwoSided = true;

		FGraph G{ Material };
		UMaterialExpressionWorldPosition* Position = G.Make<UMaterialExpressionWorldPosition>(-1700, -600);
		UMaterialExpressionTransformPosition* ToLocal = G.Make<UMaterialExpressionTransformPosition>(-1450, -600);
		UMaterialExpressionTextureCoordinate* Corner = G.Make<UMaterialExpressionTextureCoordinate>(-1450, -450);
		UMaterialExpressionTextureCoordinate* Seeds = G.Make<UMaterialExpressionTextureCoordinate>(-1450, -350);
		UMaterialExpressionTime* Time = G.Make<UMaterialExpressionTime>(-1450, -250);
		UMaterialExpressionConstant* UuPerMetre = G.Make<UMaterialExpressionConstant>(-1450, -150);
		UMaterialExpressionPixelDepth* Depth = G.Make<UMaterialExpressionPixelDepth>(-1450, 400);
		if (!G.bOk) { return false; }

		// Il punto della particella nella scatola, in metri: la posizione a
		// riposo (senza il proprio offset) riportata nel componente.
		Position->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		ToLocal->TransformSourceType = TRANSFORMPOSSOURCE_World;
		ToLocal->TransformType = TRANSFORMPOSSOURCE_Local;
		G.Connect(Position, TEXT(""), ToLocal, TEXT(""));
		Corner->CoordinateIndex = 0;
		Seeds->CoordinateIndex = 1;
		UuPerMetre->R = static_cast<float>(GeoWorld::Units::MetersToUu);

		const FPin Rain = CollectionParameter(G, Collection, TEXT("PrecipRain"), -1450, -1300);
		const FPin Snow = CollectionParameter(G, Collection, TEXT("PrecipSnow"), -1450, -1200);
		const FPin Hail = CollectionParameter(G, Collection, TEXT("PrecipHail"), -1450, -1100);
		const FPin RainVel = CollectionParameter(G, Collection, TEXT("PrecipRainVel"), -1450, -1000);
		const FPin SnowVel = CollectionParameter(G, Collection, TEXT("PrecipSnowVel"), -1450, -900);
		const FPin HailVel = CollectionParameter(G, Collection, TEXT("PrecipHailVel"), -1450, -800);
		const FPin Box = CollectionParameter(G, Collection, TEXT("PrecipBox"), -1450, -700);
		const FPin Mix = CollectionParameter(G, Collection, TEXT("PrecipMix"), -1450, 300);
		if (!G.bOk) { return false; }

		TArray<FNamedPin> VertexInputs;
		VertexInputs.Add(FNamedPin{ TEXT("Local"), FPin{ ToLocal, 0 } });
		VertexInputs.Add(FNamedPin{ TEXT("Corner"), FPin{ Corner, 0 } });
		VertexInputs.Add(FNamedPin{ TEXT("Seeds"), FPin{ Seeds, 0 } });
		VertexInputs.Add(FNamedPin{ TEXT("Clock"), FPin{ Time, 0 } });
		VertexInputs.Add(FNamedPin{ TEXT("Rain"), Rain });
		VertexInputs.Add(FNamedPin{ TEXT("Snow"), Snow });
		VertexInputs.Add(FNamedPin{ TEXT("Hail"), Hail });
		VertexInputs.Add(FNamedPin{ TEXT("RainVel"), RainVel });
		VertexInputs.Add(FNamedPin{ TEXT("SnowVel"), SnowVel });
		VertexInputs.Add(FNamedPin{ TEXT("HailVel"), HailVel });
		VertexInputs.Add(FNamedPin{ TEXT("Box"), Box });
		VertexInputs.Add(FNamedPin{ TEXT("Mix"), Mix });
		VertexInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });

		TArray<FNamedPin> PixelInputs;
		PixelInputs.Add(FNamedPin{ TEXT("Corner"), FPin{ Corner, 0 } });
		PixelInputs.Add(FNamedPin{ TEXT("Seeds"), FPin{ Seeds, 0 } });
		PixelInputs.Add(FNamedPin{ TEXT("Mix"), Mix });
		PixelInputs.Add(FNamedPin{ TEXT("Box"), Box });
		PixelInputs.Add(FNamedPin{ TEXT("Depth"), FPin{ Depth, 0 } });
		PixelInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });

		UMaterialExpressionCustom* Vertex = MakeCustom(G, TEXT("Particelle (WPO)"), PrecipitationVertexCode,
			CMOT_Float3, VertexInputs, -900, -800);
		UMaterialExpressionCustom* Pixel = MakeCustom(G, TEXT("Particelle (colore)"), PrecipitationPixelCode,
			CMOT_Float4, PixelInputs, -900, 300);
		UMaterialExpressionComponentMask* ColourMask = G.Make<UMaterialExpressionComponentMask>(-500, 250);
		UMaterialExpressionComponentMask* OpacityMask = G.Make<UMaterialExpressionComponentMask>(-500, 400);
		if (!G.bOk) { return false; }
		ColourMask->R = true;
		ColourMask->G = true;
		ColourMask->B = true;
		ColourMask->A = false;
		OpacityMask->R = false;
		OpacityMask->G = false;
		OpacityMask->B = false;
		OpacityMask->A = true;

		G.Connect(Vertex, TEXT(""), MP_WorldPositionOffset);
		G.Connect(Pixel, TEXT(""), ColourMask, TEXT(""));
		G.Connect(Pixel, TEXT(""), OpacityMask, TEXT(""));
		G.Connect(ColourMask, TEXT(""), MP_EmissiveColor);
		G.Connect(OpacityMask, TEXT(""), MP_Opacity);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  I FULMINI: M_GeoLightning
// ============================================================================

namespace
{
	const TCHAR* LightningMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoLightning");
	const TCHAR* LightningMaterialAssetName = TEXT("M_GeoLightning");

	/**
	 * Il colore di un nastro del canale (GeoLightningRenderer): un filo
	 * accecante nel quarto centrale, un alone tenue su tutto il nastro. Weight
	 * (UV1.x) e' quanto e' luminoso il pezzo; Flash (Custom Primitive Data 0)
	 * la luce del fulmine in questo istante, gia' misurata sulla luce della
	 * scena. Additivo: si somma a quello che c'e' dietro, e il bloom fa il resto.
	 */
	const TCHAR* LightningPixelCode = TEXT(R"HLSL(
float across = abs(Corner.x * 2.0 - 1.0);
float core = pow(saturate(1.0 - across * 4.0), 2.0);
float halo = pow(saturate(1.0 - across), 3.0);
float3 colour = float3(0.80, 0.86, 1.0);
return colour * (core * 80.0 + halo * 4.0) * Weight.x * Flash;
)HLSL");

	/** M_GeoLightning: Unlit, Additive, due facce. Ritorna false se un nodo non si crea. */
	bool BuildLightningGraph(UMaterial* Material)
	{
		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_Unlit);
		Material->BlendMode = BLEND_Additive;
		Material->TwoSided = true;

		FGraph G{ Material };
		UMaterialExpressionTextureCoordinate* Corner = G.Make<UMaterialExpressionTextureCoordinate>(-900, -150);
		UMaterialExpressionTextureCoordinate* Weight = G.Make<UMaterialExpressionTextureCoordinate>(-900, -50);
		UMaterialExpressionScalarParameter* Flash = G.PrimitiveData(TEXT("Flash"), 0, -900, 50);
		if (!G.bOk) { return false; }
		Corner->CoordinateIndex = 0;
		Weight->CoordinateIndex = 1;

		TArray<FNamedPin> Inputs;
		Inputs.Add(FNamedPin{ TEXT("Corner"), FPin{ Corner, 0 } });
		Inputs.Add(FNamedPin{ TEXT("Weight"), FPin{ Weight, 0 } });
		Inputs.Add(FNamedPin{ TEXT("Flash"), FPin{ Flash, 0 } });
		UMaterialExpressionCustom* Pixel = MakeCustom(G, TEXT("Fulmine (colore)"), LightningPixelCode, CMOT_Float3, Inputs, -500, -50);
		if (!G.bOk) { return false; }
		G.Connect(Pixel, TEXT(""), MP_EmissiveColor);
		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  LE NUVOLE: T_GeoWeatherDefault e M_GeoClouds
// ============================================================================

namespace
{
	const TCHAR* CloudMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoClouds");
	const TCHAR* CloudMaterialAssetName = TEXT("M_GeoClouds");

	/**
	 * Il corpo del nodo Custom: il testo di Weather/CloudShader.inl, che il
	 * preprocessore trasforma in una stringa (#__VA_ARGS__). E' lo stesso testo
	 * che i test compilano come C++ (geoweather_main.cpp, sezione 15): quello
	 * che si e' provato e' quello che gira. I commenti spariscono e le righe
	 * diventano una sola: per HLSL non fa differenza.
	 */
#define GEO_CLOUD_SHADER(...) #__VA_ARGS__
	const char* CloudShaderCode =
#include "Weather/CloudShader.inl"
		;
#undef GEO_CLOUD_SHADER

	/**
	 * La texture di riposo delle mappe del meteo: tutto zero, alfa pieno. Per
	 * le nuvole vuol dire nessuna nube di pioggia, per il suolo nessuna
	 * grandine. Si crea prima di tutti i materiali che la usano.
	 */
	UTexture2D* CreateOrLoadWeatherDefaultTexture()
	{
		return CreateOrLoadFlatDataTexture(WeatherDefaultTexturePackagePath, WeatherDefaultTextureAssetName, 0, 0, 0, 255);
	}

	/**
	 * M_GeoClouds: il materiale di una VolumetricCloud. Dominio Volume,
	 * Additive, Default Lit: il motore attraversa lo strato a passi e a ogni
	 * passo chiede al materiale com'e' l'aria li'.
	 *
	 *   WorldPosition (TruncateLWC), MPC_GeoWeather (6 vettori), CloudWeatherMap
	 *       --> Custom "Nuvole (densita')" = float4(estinzione, lampo, densita', pioggia)
	 *            \--R--> Extinction (il pin SubsurfaceColor, nel dominio Volume)
	 *            \--G--> x colore del lampo --> Emissive
	 *   Constant 0,9 --> Base Color (l'albedo: quanta luce la nuvola diffonde invece di assorbire)
	 *
	 * NOTA UE: l'estinzione e' "per metro", come nei materiali delle nuvole
	 * del motore. Se le nuvole sembrano troppo trasparenti o troppo dense,
	 * geo.Weather.CloudDensity la scala senza rifare il materiale.
	 */
	bool BuildCloudGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherCollectionPackagePath, WeatherCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		UTexture2D* DefaultTexture = LoadObject<UTexture2D>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherDefaultTexturePackagePath, WeatherDefaultTextureAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection || !DefaultTexture)
		{
			Report(TEXT("M_GeoClouds: mancano MPC_GeoWeather o T_GeoWeatherDefault."), FColor::Red);
			return false;
		}

		Material->MaterialDomain = MD_Volume;
		Material->BlendMode = BLEND_Additive;
		Material->SetShadingModel(MSM_DefaultLit);
		// OBBLIGATORIO (UE 5.8): senza, la VolumetricCloud scrive in rosso "does
		// not have the UsedWithVolumetricCloud flag set" e disegna il materiale
		// di ripiego: una nebbia bianca su tutto.
		SetUsageFlag(Material, TEXT("bUsedWithVolumetricCloud"));

		FGraph G{ Material };
		// La posizione del campione: senza offset (un volume non ne ha), in float normale.
		const FPin Position = TruncatedWorldPosition(G, false, -1500, -500);
		const FPin Map = CollectionParameter(G, Collection, TEXT("CloudMap"), -1500, -350);
		const FPin Shift = CollectionParameter(G, Collection, TEXT("CloudShift"), -1500, -250);
		const FPin Layer = CollectionParameter(G, Collection, TEXT("CloudLayer"), -1500, -150);
		const FPin Look = CollectionParameter(G, Collection, TEXT("CloudLook"), -1500, -50);
		const FPin Flash = CollectionParameter(G, Collection, TEXT("CloudFlash"), -1500, 50);
		const FPin Fair = CollectionParameter(G, Collection, TEXT("CloudFair"), -1500, 150);
		UMaterialExpressionTextureObjectParameter* WeatherMap = G.Make<UMaterialExpressionTextureObjectParameter>(-1500, 300);
		if (!G.bOk) { return false; }
		WeatherMap->ParameterName = TEXT("CloudWeatherMap");
		WeatherMap->Texture = DefaultTexture;
		// Dati, non colori: lineare. Il default deve essere lineare anche lui.
		WeatherMap->SamplerType = SAMPLERTYPE_LinearColor;

		// Nel nodo Custom una texture si chiama come l'ingresso ("Weather") e
		// il suo campionatore "WeatherSampler": i nomi che usa CloudShader.inl.
		TArray<FNamedPin> Inputs;
		Inputs.Add(FNamedPin{ TEXT("Pos"), Position });
		Inputs.Add(FNamedPin{ TEXT("Map"), Map });
		Inputs.Add(FNamedPin{ TEXT("Shift"), Shift });
		Inputs.Add(FNamedPin{ TEXT("Layer"), Layer });
		Inputs.Add(FNamedPin{ TEXT("Look"), Look });
		Inputs.Add(FNamedPin{ TEXT("Flash"), Flash });
		Inputs.Add(FNamedPin{ TEXT("Fair"), Fair });
		Inputs.Add(FNamedPin{ TEXT("Weather"), FPin{ WeatherMap, 0 } });
		const FString Code(ANSI_TO_TCHAR(CloudShaderCode));
		UMaterialExpressionCustom* Density = MakeCustom(G, TEXT("Nuvole (densita')"), *Code, CMOT_Float4, Inputs, -900, -100);

		UMaterialExpressionComponentMask* Extinction = G.Make<UMaterialExpressionComponentMask>(-500, -200);
		UMaterialExpressionComponentMask* Glow = G.Make<UMaterialExpressionComponentMask>(-500, 0);
		UMaterialExpressionConstant3Vector* FlashColour = G.Make<UMaterialExpressionConstant3Vector>(-500, 120);
		UMaterialExpressionMultiply* Emissive = G.Make<UMaterialExpressionMultiply>(-300, 50);
		UMaterialExpressionConstant* Albedo = G.Make<UMaterialExpressionConstant>(-300, -350);
		if (!G.bOk) { return false; }
		Extinction->R = true;
		Extinction->G = false;
		Extinction->B = false;
		Extinction->A = false;
		Glow->R = false;
		Glow->G = true;
		Glow->B = false;
		Glow->A = false;
		FlashColour->Constant = FLinearColor(0.75f, 0.82f, 1.0f);
		Albedo->R = 0.9f;

		G.Connect(Density, TEXT(""), Extinction, TEXT(""));
		G.Connect(Density, TEXT(""), Glow, TEXT(""));
		G.Connect(Glow, TEXT(""), Emissive, TEXT("A"));
		G.Connect(FlashColour, TEXT(""), Emissive, TEXT("B"));
		// Nel dominio Volume il pin SubsurfaceColor e' l'estinzione (l'editor lo chiama "Extinction").
		G.Connect(Extinction, TEXT(""), MP_SubsurfaceColor);
		G.Connect(Emissive, TEXT(""), MP_EmissiveColor);
		G.Connect(Albedo, TEXT(""), MP_BaseColor);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  LA VEGETAZIONE: M_GeoVegetation
// ============================================================================

namespace
{
	const TCHAR* VegetationMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoVegetation");
	const TCHAR* VegetationMaterialAssetName = TEXT("M_GeoVegetation");

	/**
	 * I due nodi Custom: il testo di Vegetation/VegetationShader.inl, una
	 * macro per blocco. Si include due volte, ogni volta con una sola macro
	 * che fa stringa e l'altra vuota. E' lo stesso testo che i test compilano
	 * come C++ (geovegetation_main.cpp, sezione 6).
	 */
#define GEO_VEGETATION_COLOUR(...) #__VA_ARGS__
#define GEO_VEGETATION_WIND(...)
	const char* VegetationColourCode =
#include "Vegetation/VegetationShader.inl"
		;
#undef GEO_VEGETATION_COLOUR
#undef GEO_VEGETATION_WIND
#define GEO_VEGETATION_COLOUR(...)
#define GEO_VEGETATION_WIND(...) #__VA_ARGS__
	const char* VegetationWindCode =
#include "Vegetation/VegetationShader.inl"
		;
#undef GEO_VEGETATION_COLOUR
#undef GEO_VEGETATION_WIND

	/** Un dato per istanza (Per Instance Custom Data) dei componenti degli alberi. */
	FPin InstanceFloat(FGraph& G, uint32 Index, int32 X, int32 Y)
	{
		UMaterialExpressionPerInstanceCustomData* Node = G.Make<UMaterialExpressionPerInstanceCustomData>(X, Y);
		if (!Node) { return FPin{}; }
		Node->DataIndex = Index;
		return FPin{ Node, 0 };
	}

	/**
	 * M_GeoVegetation: il materiale degli alberi (UGeoVegetationSubsystem).
	 * Default Lit, opaco, per componenti di istanze.
	 *
	 *   PerInstanceCustomData 0,1,2 (il verde dell'istanza) --Append--> Leaf
	 *   VertexColor RGB (chioma/tronco, luce, altezza) -------------> Paint
	 *   VertexNormalWS, WorldPosition, MPC_GeoWeather GroundWeather e GroundFrame
	 *       --> Custom "Alberi (colore)" = float4(colore, ruvidita')
	 *   Paint, MPC_GeoWeather VegetationWind, PerInstanceCustomData 3 (altezza m)
	 *   e 4 (caso) --> Custom "Alberi (vento)" --> World Position Offset
	 *
	 * NOTA UE: bUsedWithInstancedStaticMeshes e' OBBLIGATORIO. Senza, sui
	 * componenti di istanze il motore usa il materiale di default (grigio a
	 * scacchi) e lo dice solo nell'Output Log. DitheredLODTransition fa
	 * sfumare il passaggio dalla forma dettagliata a quella semplice.
	 */
	bool BuildVegetationGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherCollectionPackagePath, WeatherCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection)
		{
			Report(TEXT("M_GeoVegetation: manca MPC_GeoWeather."), FColor::Red);
			return false;
		}

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_DefaultLit);
		Material->bUsedWithInstancedStaticMeshes = true;
		Material->DitheredLODTransition = true;
		// I modelli della libreria sono Nanite (geo.Vegetation.CreateModels).
		// Con il World Position Offset (il vento) Nanite vuole sapere quanto al
		// massimo si spostano i vertici, per non tagliare via un albero piegato
		// fuori dai suoi bounds: la cima va al piu' al 15% dell'altezza
		// (VegetationShader.inl), 4,5 m per l'albero piu' alto, 30 m.
		Material->bUsedWithNanite = true;
		Material->MaxWorldPositionOffsetDisplacement = 500.0f;

		FGraph G{ Material };
		const FPin Red = InstanceFloat(G, 0, -1600, -400);
		const FPin Green = InstanceFloat(G, 1, -1600, -300);
		const FPin Blue = InstanceFloat(G, 2, -1600, -200);
		const FPin Size = InstanceFloat(G, 3, -1600, 600);
		const FPin Phase = InstanceFloat(G, 4, -1600, 700);
		UMaterialExpressionAppendVector* RedGreen = G.Make<UMaterialExpressionAppendVector>(-1350, -350);
		UMaterialExpressionAppendVector* Leaf = G.Make<UMaterialExpressionAppendVector>(-1150, -300);
		UMaterialExpressionVertexColor* Paint = G.Make<UMaterialExpressionVertexColor>(-1350, -100);
		UMaterialExpressionVertexNormalWS* Normal = G.Make<UMaterialExpressionVertexNormalWS>(-1350, 0);
		UMaterialExpressionConstant* UuPerMetre = G.Make<UMaterialExpressionConstant>(-1350, 450);
		if (!G.bOk || !Red.Node || !Green.Node || !Blue.Node || !Size.Node || !Phase.Node) { return false; }
		UuPerMetre->R = static_cast<float>(GeoWorld::Units::MetersToUu);
		G.Connect(Red.Node, TEXT(""), RedGreen, TEXT("A"));
		G.Connect(Green.Node, TEXT(""), RedGreen, TEXT("B"));
		G.Connect(RedGreen, TEXT(""), Leaf, TEXT("A"));
		G.Connect(Blue.Node, TEXT(""), Leaf, TEXT("B"));

		// Il colore del vertice come float3: l'uscita con i canali RGB (si
		// cerca per maschera, non per nome: vedi FindOutputByChannels).
		const int32 PaintRgb = FindOutputByChannels(Paint, true, true, true, false);
		const FPin PaintPin{ Paint, PaintRgb == INDEX_NONE ? 0 : PaintRgb };

		TArray<FNamedPin> ColourInputs;
		ColourInputs.Add(FNamedPin{ TEXT("Leaf"), FPin{ Leaf, 0 } });
		ColourInputs.Add(FNamedPin{ TEXT("Paint"), PaintPin });
		ColourInputs.Add(FNamedPin{ TEXT("Normal"), FPin{ Normal, 0 } });
		ColourInputs.Add(FNamedPin{ TEXT("Pos"), TruncatedWorldPosition(G, false, -1350, 100) });
		ColourInputs.Add(FNamedPin{ TEXT("Ground"), CollectionParameter(G, Collection, TEXT("GroundWeather"), -1350, 200) });
		ColourInputs.Add(FNamedPin{ TEXT("Frame"), CollectionParameter(G, Collection, TEXT("GroundFrame"), -1350, 300) });
		ColourInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });
		const FString ColourCode(ANSI_TO_TCHAR(VegetationColourCode));
		UMaterialExpressionCustom* Colour = MakeCustom(G, TEXT("Alberi (colore)"), *ColourCode, CMOT_Float4, ColourInputs, -700, -100);

		TArray<FNamedPin> WindInputs;
		WindInputs.Add(FNamedPin{ TEXT("Paint"), PaintPin });
		WindInputs.Add(FNamedPin{ TEXT("Wind"), CollectionParameter(G, Collection, TEXT("VegetationWind"), -1350, 550) });
		WindInputs.Add(FNamedPin{ TEXT("Size"), Size });
		WindInputs.Add(FNamedPin{ TEXT("Phase"), Phase });
		WindInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });
		const FString WindCode(ANSI_TO_TCHAR(VegetationWindCode));
		UMaterialExpressionCustom* Wind = MakeCustom(G, TEXT("Alberi (vento)"), *WindCode, CMOT_Float3, WindInputs, -700, 500);

		UMaterialExpressionComponentMask* ColourMask = G.Make<UMaterialExpressionComponentMask>(-350, -150);
		UMaterialExpressionComponentMask* RoughMask = G.Make<UMaterialExpressionComponentMask>(-350, 0);
		if (!G.bOk) { return false; }
		ColourMask->R = true;
		ColourMask->G = true;
		ColourMask->B = true;
		ColourMask->A = false;
		RoughMask->R = false;
		RoughMask->G = false;
		RoughMask->B = false;
		RoughMask->A = true;
		G.Connect(Colour, TEXT(""), ColourMask, TEXT(""));
		G.Connect(Colour, TEXT(""), RoughMask, TEXT(""));
		G.Connect(ColourMask, TEXT(""), MP_BaseColor);
		G.Connect(RoughMask, TEXT(""), MP_Roughness);
		G.Connect(Wind, TEXT(""), MP_WorldPositionOffset);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  GLI EDIFICI: M_GeoBuilding
// ============================================================================

namespace
{
	const TCHAR* BuildingMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoBuilding");
	const TCHAR* BuildingMaterialAssetName = TEXT("M_GeoBuilding");

	/** Il nodo Custom: il testo di Buildings/BuildingShader.inl (i test lo compilano come C++). */
#define GEO_BUILDING_COLOUR(...) #__VA_ARGS__
#define GEO_BUILDING_LIGHTS(...)
	const char* BuildingColourCode =
#include "Buildings/BuildingShader.inl"
		;
#undef GEO_BUILDING_COLOUR
#undef GEO_BUILDING_LIGHTS
#define GEO_BUILDING_COLOUR(...)
#define GEO_BUILDING_LIGHTS(...) #__VA_ARGS__
	const char* BuildingLightsCode =
#include "Buildings/BuildingShader.inl"
		;
#undef GEO_BUILDING_COLOUR
#undef GEO_BUILDING_LIGHTS

	/**
	 * M_GeoBuilding: il materiale degli edifici estrusi (UGeoBuildingsSubsystem).
	 * Default Lit, opaco.
	 *
	 *   VertexColor RGB + A --Append--> Paint (colore sRGB; A: 1 muro, 0 tetto)
	 *   TexCoord 0 (Facade: metri lungo il muro, metri sopra la base)
	 *   TexCoord 1 (Style: altezza di un piano, caso dell'edificio)
	 *   VertexNormalWS, WorldPosition, MPC_GeoWeather GroundWeather e GroundFrame
	 *       --> Custom "Edifici (colore)" = float4(colore, ruvidita')
	 *   Paint, Facade, Style, VertexNormalWS, MPC_GeoWeather SkyNight
	 *       --> Custom "Edifici (luci)" = le finestre accese di notte --> Emissive
	 *       --> Base Color (RGB), Roughness (A)
	 *
	 * NOTA UE: le finestre sono DISEGNATE dal materiale (BuildingShader.inl),
	 * non sono triangoli: una facciata e' un quadrilatero solo. Il colore del
	 * vertice arriva dal componente cosi' com'e' (byte / 255): lo shader lo
	 * tratta come sRGB e lo porta in lineare.
	 */
	bool BuildBuildingGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherCollectionPackagePath, WeatherCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection)
		{
			Report(TEXT("M_GeoBuilding: manca MPC_GeoWeather."), FColor::Red);
			return false;
		}

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_DefaultLit);

		FGraph G{ Material };
		UMaterialExpressionVertexColor* VertexPaint = G.Make<UMaterialExpressionVertexColor>(-1600, -300);
		UMaterialExpressionAppendVector* PaintColour = G.Make<UMaterialExpressionAppendVector>(-1350, -300);
		UMaterialExpressionTextureCoordinate* Facade = G.Make<UMaterialExpressionTextureCoordinate>(-1350, -150);
		UMaterialExpressionTextureCoordinate* Style = G.Make<UMaterialExpressionTextureCoordinate>(-1350, -50);
		UMaterialExpressionVertexNormalWS* Normal = G.Make<UMaterialExpressionVertexNormalWS>(-1350, 50);
		UMaterialExpressionConstant* UuPerMetre = G.Make<UMaterialExpressionConstant>(-1350, 450);
		if (!G.bOk) { return false; }
		Facade->CoordinateIndex = 0;
		Style->CoordinateIndex = 1;
		UuPerMetre->R = static_cast<float>(GeoWorld::Units::MetersToUu);

		// Il colore del vertice in un float4: le uscite RGB e A (per maschera:
		// vedi FindOutputByChannels), unite da un Append.
		const int32 PaintRgb = FindOutputByChannels(VertexPaint, true, true, true, false);
		const int32 PaintAlpha = FindOutputByChannels(VertexPaint, false, false, false, true);
		if (PaintRgb == INDEX_NONE || PaintAlpha == INDEX_NONE)
		{
			Report(TEXT("M_GeoBuilding: il nodo VertexColor non ha le uscite RGB e A."), FColor::Red);
			return false;
		}
		PaintColour->A.Connect(PaintRgb, VertexPaint);
		PaintColour->B.Connect(PaintAlpha, VertexPaint);

		TArray<FNamedPin> ColourInputs;
		ColourInputs.Add(FNamedPin{ TEXT("Paint"), FPin{ PaintColour, 0 } });
		ColourInputs.Add(FNamedPin{ TEXT("Facade"), FPin{ Facade, 0 } });
		ColourInputs.Add(FNamedPin{ TEXT("Style"), FPin{ Style, 0 } });
		ColourInputs.Add(FNamedPin{ TEXT("Normal"), FPin{ Normal, 0 } });
		ColourInputs.Add(FNamedPin{ TEXT("Pos"), TruncatedWorldPosition(G, false, -1350, 150) });
		ColourInputs.Add(FNamedPin{ TEXT("Ground"), CollectionParameter(G, Collection, TEXT("GroundWeather"), -1350, 250) });
		ColourInputs.Add(FNamedPin{ TEXT("Frame"), CollectionParameter(G, Collection, TEXT("GroundFrame"), -1350, 350) });
		ColourInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });
		const FString ColourCode(ANSI_TO_TCHAR(BuildingColourCode));
		UMaterialExpressionCustom* Colour = MakeCustom(G, TEXT("Edifici (colore)"), *ColourCode, CMOT_Float4, ColourInputs, -700, -100);

		UMaterialExpressionComponentMask* ColourMask = G.Make<UMaterialExpressionComponentMask>(-350, -150);
		UMaterialExpressionComponentMask* RoughMask = G.Make<UMaterialExpressionComponentMask>(-350, 0);
		if (!G.bOk) { return false; }
		ColourMask->R = true;
		ColourMask->G = true;
		ColourMask->B = true;
		ColourMask->A = false;
		RoughMask->R = false;
		RoughMask->G = false;
		RoughMask->B = false;
		RoughMask->A = true;
		G.Connect(Colour, TEXT(""), ColourMask, TEXT(""));
		G.Connect(Colour, TEXT(""), RoughMask, TEXT(""));
		G.Connect(ColourMask, TEXT(""), MP_BaseColor);
		G.Connect(RoughMask, TEXT(""), MP_Roughness);

		// Le finestre accese: lo stesso disegno delle finestre, acceso dal cielo.
		TArray<FNamedPin> LightInputs;
		LightInputs.Add(FNamedPin{ TEXT("Paint"), FPin{ PaintColour, 0 } });
		LightInputs.Add(FNamedPin{ TEXT("Facade"), FPin{ Facade, 0 } });
		LightInputs.Add(FNamedPin{ TEXT("Style"), FPin{ Style, 0 } });
		LightInputs.Add(FNamedPin{ TEXT("Normal"), FPin{ Normal, 0 } });
		LightInputs.Add(FNamedPin{ TEXT("Night"), CollectionParameter(G, Collection, TEXT("SkyNight"), -1350, 550) });
		const FString LightsCode(ANSI_TO_TCHAR(BuildingLightsCode));
		UMaterialExpressionCustom* Lights = MakeCustom(G, TEXT("Edifici (luci)"), *LightsCode, CMOT_Float3, LightInputs, -700, 300);
		G.Connect(Lights, TEXT(""), MP_EmissiveColor);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  IL CIELO DI NOTTE: M_GeoNightSky
// ============================================================================

namespace
{
	const TCHAR* NightSkyMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoNightSky");
	const TCHAR* NightSkyMaterialAssetName = TEXT("M_GeoNightSky");

	/** Il nodo Custom: il testo di Sky/NightSkyShader.inl (i test lo compilano come C++). */
#define GEO_NIGHT_SKY(...) #__VA_ARGS__
	const char* NightSkyCode =
#include "Sky/NightSkyShader.inl"
		;
#undef GEO_NIGHT_SKY

	/** Un flag booleano del materiale PER NOME (vedi SetUsageFlag), acceso o spento. */
	bool SetMaterialFlag(UMaterial* Material, const TCHAR* PropertyName, bool bValue)
	{
		FBoolProperty* Flag = Material ? FindFProperty<FBoolProperty>(UMaterial::StaticClass(), FName(PropertyName)) : nullptr;
		if (!Flag)
		{
			Report(FString::Printf(TEXT("%s: questa versione del motore non ha %s (controllalo a mano in Details)."),
				Material ? *Material->GetName() : TEXT("?"), PropertyName), FColor::Yellow);
			return false;
		}
		Flag->SetPropertyValue_InContainer(Material, bValue);
		return true;
	}

	/**
	 * M_GeoNightSky: stelle, Via Lattea e luna, sulla sfera enorme che
	 * UGeoSkySubsystem tiene attorno alla camera. Unlit, ADDITIVO (aggiunge
	 * luce al cielo dietro, non lo copre), due facce (la camera sta dentro).
	 *
	 *   CameraVectorWS, MPC_GeoWeather SkyEquatorX/Y/Z, SkyMoon, SkySun, SkyNight,
	 *   SkyStars (le stelle finte si spengono con quelle vere)
	 *       --> Custom "Cielo di notte" (float3) --> Emissive
	 *
	 * NOTA UE: un oggetto trasparente a 100 km riceverebbe tutta la nebbia e la
	 * prospettiva aerea: le stelle sparirebbero nel bianco. "Apply Fogging" e
	 * "Apply Cloud Fogging" si spengono (per nome: i campi cambiano fra le
	 * versioni). "Responsive AA" tiene le stelle, piccole come un pixel, al
	 * riparo dalla sfocatura dell'antialiasing temporale.
	 */
	bool BuildNightSkyGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherCollectionPackagePath, WeatherCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection)
		{
			Report(TEXT("M_GeoNightSky: manca MPC_GeoWeather."), FColor::Red);
			return false;
		}

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_Unlit);
		Material->BlendMode = BLEND_Additive;
		Material->TwoSided = true;
		SetMaterialFlag(Material, TEXT("bUseTranslucencyVertexFog"), false);
		SetMaterialFlag(Material, TEXT("bApplyCloudFogging"), false);
		SetMaterialFlag(Material, TEXT("bEnableResponsiveAA"), true);

		FGraph G{ Material };
		UMaterialExpressionCameraVectorWS* View = G.Make<UMaterialExpressionCameraVectorWS>(-1350, -300);
		if (!G.bOk) { return false; }
		TArray<FNamedPin> Inputs;
		Inputs.Add(FNamedPin{ TEXT("View"), FPin{ View, 0 } });
		Inputs.Add(FNamedPin{ TEXT("EqX"), CollectionParameter(G, Collection, TEXT("SkyEquatorX"), -1350, -200) });
		Inputs.Add(FNamedPin{ TEXT("EqY"), CollectionParameter(G, Collection, TEXT("SkyEquatorY"), -1350, -100) });
		Inputs.Add(FNamedPin{ TEXT("EqZ"), CollectionParameter(G, Collection, TEXT("SkyEquatorZ"), -1350, 0) });
		Inputs.Add(FNamedPin{ TEXT("Moon"), CollectionParameter(G, Collection, TEXT("SkyMoon"), -1350, 100) });
		Inputs.Add(FNamedPin{ TEXT("Sun"), CollectionParameter(G, Collection, TEXT("SkySun"), -1350, 200) });
		Inputs.Add(FNamedPin{ TEXT("Night"), CollectionParameter(G, Collection, TEXT("SkyNight"), -1350, 300) });
		Inputs.Add(FNamedPin{ TEXT("Catalog"), CollectionParameter(G, Collection, TEXT("SkyStars"), -1350, 400) });
		const FString Code(ANSI_TO_TCHAR(NightSkyCode));
		UMaterialExpressionCustom* Sky = MakeCustom(G, TEXT("Cielo di notte"), *Code, CMOT_Float3, Inputs, -700, 0);
		G.Connect(Sky, TEXT(""), MP_EmissiveColor);

		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  I LAMPIONI: M_GeoStreetLight (i punti luce) e M_GeoStreetLamp (i pali)
// ============================================================================

namespace
{
	const TCHAR* StreetLightMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoStreetLight");
	const TCHAR* StreetLightMaterialAssetName = TEXT("M_GeoStreetLight");
	const TCHAR* StreetLampMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoStreetLamp");
	const TCHAR* StreetLampMaterialAssetName = TEXT("M_GeoStreetLamp");

	/** I nodi Custom: il testo di Roads/StreetLightShader.inl (i test lo compilano come C++). */
#define GEO_STREETLIGHT_SPRITE(...) #__VA_ARGS__
#define GEO_STREETLIGHT_GLOW(...)
#define GEO_STREETLIGHT_LAMP(...)
	const char* StreetLightSpriteCode =
#include "Roads/StreetLightShader.inl"
		;
#undef GEO_STREETLIGHT_SPRITE
#undef GEO_STREETLIGHT_GLOW
#undef GEO_STREETLIGHT_LAMP
#define GEO_STREETLIGHT_SPRITE(...)
#define GEO_STREETLIGHT_GLOW(...) #__VA_ARGS__
#define GEO_STREETLIGHT_LAMP(...)
	const char* StreetLightGlowCode =
#include "Roads/StreetLightShader.inl"
		;
#undef GEO_STREETLIGHT_SPRITE
#undef GEO_STREETLIGHT_GLOW
#undef GEO_STREETLIGHT_LAMP
#define GEO_STREETLIGHT_SPRITE(...)
#define GEO_STREETLIGHT_GLOW(...)
#define GEO_STREETLIGHT_LAMP(...) #__VA_ARGS__
	const char* StreetLampGlassCode =
#include "Roads/StreetLightShader.inl"
		;
#undef GEO_STREETLIGHT_SPRITE
#undef GEO_STREETLIGHT_GLOW
#undef GEO_STREETLIGHT_LAMP

	/** La posizione della camera come float3 normale (cm), come TruncatedWorldPosition. */
	FPin TruncatedCameraPosition(FGraph& G, int32 X, int32 Y)
	{
		UMaterialExpressionCameraPositionWS* Camera = G.Make<UMaterialExpressionCameraPositionWS>(X - 250, Y);
		if (!Camera) { return FPin{}; }
		if (UClass* TruncateClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionTruncateLWC")))
		{
			UMaterialExpression* Truncate = UMaterialEditingLibrary::CreateMaterialExpression(G.Material, TruncateClass, X, Y);
			if (Truncate && UMaterialEditingLibrary::ConnectMaterialExpressions(Camera, TEXT(""), Truncate, TEXT("")))
			{
				return FPin{ Truncate, 0 };
			}
		}
		return FPin{ Camera, 0 };
	}

	/** Il colore del vertice come float4 (RGB + A, per maschera: vedi FindOutputByChannels). */
	FPin VertexPaint4(FGraph& G, int32 X, int32 Y)
	{
		UMaterialExpressionVertexColor* Paint = G.Make<UMaterialExpressionVertexColor>(X - 250, Y);
		UMaterialExpressionAppendVector* Append = G.Make<UMaterialExpressionAppendVector>(X, Y);
		if (!Paint || !Append) { return FPin{}; }
		const int32 Rgb = FindOutputByChannels(Paint, true, true, true, false);
		const int32 Alpha = FindOutputByChannels(Paint, false, false, false, true);
		if (Rgb == INDEX_NONE || Alpha == INDEX_NONE)
		{
			Report(FString::Printf(TEXT("%s: il nodo VertexColor non ha le uscite RGB e A."), *MaterialName(G)), FColor::Red);
			G.bOk = false;
			return FPin{};
		}
		Append->A.Connect(Rgb, Paint);
		Append->B.Connect(Alpha, Paint);
		return FPin{ Append, 0 };
	}

	/** Il colore del lampione (dati per istanza 0, 1, 2) come float3. */
	FPin LampTint(FGraph& G, int32 X, int32 Y)
	{
		const FPin Red = InstanceFloat(G, 0, X - 450, Y - 50);
		const FPin Green = InstanceFloat(G, 1, X - 450, Y + 50);
		const FPin Blue = InstanceFloat(G, 2, X - 450, Y + 150);
		UMaterialExpressionAppendVector* RedGreen = G.Make<UMaterialExpressionAppendVector>(X - 200, Y);
		UMaterialExpressionAppendVector* Tint = G.Make<UMaterialExpressionAppendVector>(X, Y + 50);
		if (!Red.Node || !Green.Node || !Blue.Node || !RedGreen || !Tint) { G.bOk = false; return FPin{}; }
		G.Connect(Red.Node, TEXT(""), RedGreen, TEXT("A"));
		G.Connect(Green.Node, TEXT(""), RedGreen, TEXT("B"));
		G.Connect(RedGreen, TEXT(""), Tint, TEXT("A"));
		G.Connect(Blue.Node, TEXT(""), Tint, TEXT("B"));
		return FPin{ Tint, 0 };
	}

	UMaterialParameterCollection* LoadWeatherCollectionFor(const TCHAR* MaterialLabel)
	{
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr,
			*FString::Printf(TEXT("%s.%s"), WeatherCollectionPackagePath, WeatherCollectionAssetName), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!Collection) { Report(FString::Printf(TEXT("%s: manca MPC_GeoWeather."), MaterialLabel), FColor::Red); }
		return Collection;
	}

	/**
	 * M_GeoStreetLight: i punti luce dei lampioni (UGeoStreetLightsSubsystem),
	 * un quadratino di 5 cm per lampione che il materiale apre verso la camera.
	 * Unlit, ADDITIVO (aggiunge luce, non copre), due facce, per componenti di
	 * istanze.
	 *
	 *   WorldPosition (senza offset), CameraPositionWS, VertexColor (l'angolo),
	 *   MPC StreetLightView --> Custom "Lampioni (punto)" --> World Position Offset
	 *   VertexColor, WorldPosition, CameraPositionWS, PerInstanceCustomData
	 *   0..2 (il colore) e 3 (la soglia), MPC StreetLights e StreetLightView
	 *       --> Custom "Lampioni (bagliore)" --> Emissive
	 *
	 * NOTA UE: la nebbia resta accesa (i lampioni lontani si perdono nella
	 * foschia, come quelli veri); "Responsive AA" tiene i puntini, piccoli come
	 * un paio di pixel, al riparo dalla sfocatura dell'antialiasing temporale.
	 */
	bool BuildStreetLightGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadWeatherCollectionFor(TEXT("M_GeoStreetLight"));
		if (!Collection) { return false; }

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_Unlit);
		Material->BlendMode = BLEND_Additive;
		Material->TwoSided = true;
		Material->bUsedWithInstancedStaticMeshes = true;
		SetMaterialFlag(Material, TEXT("bEnableResponsiveAA"), true);

		FGraph G{ Material };
		const FPin Corner = VertexPaint4(G, -1350, -500);
		const FPin Rest = TruncatedWorldPosition(G, true, -1350, -400);
		const FPin Pos = TruncatedWorldPosition(G, false, -1350, 100);
		const FPin Cam = TruncatedCameraPosition(G, -1350, -300);
		const FPin View = CollectionParameter(G, Collection, TEXT("StreetLightView"), -1350, -200);
		const FPin Lights = CollectionParameter(G, Collection, TEXT("StreetLights"), -1350, 400);
		const FPin Tint = LampTint(G, -1350, 200);
		const FPin Switch = InstanceFloat(G, 3, -1350, 350);
		UMaterialExpressionConstant* UuPerMetre = G.Make<UMaterialExpressionConstant>(-1350, 0);
		if (!G.bOk || !Corner.Node || !Rest.Node || !Pos.Node || !Cam.Node || !Tint.Node || !Switch.Node) { return false; }
		UuPerMetre->R = static_cast<float>(GeoWorld::Units::MetersToUu);

		TArray<FNamedPin> VertexInputs;
		VertexInputs.Add(FNamedPin{ TEXT("Pos"), Rest });
		VertexInputs.Add(FNamedPin{ TEXT("Cam"), Cam });
		VertexInputs.Add(FNamedPin{ TEXT("Corner"), Corner });
		VertexInputs.Add(FNamedPin{ TEXT("View"), View });
		VertexInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });
		const FString VertexCode(ANSI_TO_TCHAR(StreetLightSpriteCode));
		UMaterialExpressionCustom* Sprite = MakeCustom(G, TEXT("Lampioni (punto)"), *VertexCode, CMOT_Float3, VertexInputs, -700, -400);

		TArray<FNamedPin> PixelInputs;
		PixelInputs.Add(FNamedPin{ TEXT("Corner"), Corner });
		PixelInputs.Add(FNamedPin{ TEXT("Pos"), Pos });
		PixelInputs.Add(FNamedPin{ TEXT("Cam"), Cam });
		PixelInputs.Add(FNamedPin{ TEXT("Tint"), Tint });
		PixelInputs.Add(FNamedPin{ TEXT("Switch"), Switch });
		PixelInputs.Add(FNamedPin{ TEXT("Lights"), Lights });
		PixelInputs.Add(FNamedPin{ TEXT("View"), View });
		PixelInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });
		const FString PixelCode(ANSI_TO_TCHAR(StreetLightGlowCode));
		UMaterialExpressionCustom* Glow = MakeCustom(G, TEXT("Lampioni (bagliore)"), *PixelCode, CMOT_Float3, PixelInputs, -700, 200);

		G.Connect(Sprite, TEXT(""), MP_WorldPositionOffset);
		G.Connect(Glow, TEXT(""), MP_EmissiveColor);
		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}

	/**
	 * M_GeoStreetLamp: i pali (StreetLights.h BuildLampMesh). Default Lit,
	 * opaco, due facce, per componenti di istanze.
	 *
	 *   VertexColor RGB (il metallo, sRGB) --al quadrato--> Base Color
	 *   VertexColor (A: il vetro), PerInstanceCustomData 0..3, MPC StreetLights
	 *       --> Custom "Lampioni (vetro)" --> Emissive
	 */
	bool BuildStreetLampGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadWeatherCollectionFor(TEXT("M_GeoStreetLamp"));
		if (!Collection) { return false; }

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_DefaultLit);
		Material->TwoSided = true;
		Material->bUsedWithInstancedStaticMeshes = true;
		Material->DitheredLODTransition = true;

		FGraph G{ Material };
		UMaterialExpressionVertexColor* Metal = G.Make<UMaterialExpressionVertexColor>(-1100, -300);
		UMaterialExpressionMultiply* Linear = G.Make<UMaterialExpressionMultiply>(-800, -300);
		UMaterialExpressionConstant* Metallic = G.Make<UMaterialExpressionConstant>(-800, -150);
		UMaterialExpressionConstant* Roughness = G.Make<UMaterialExpressionConstant>(-800, -50);
		const FPin Paint = VertexPaint4(G, -1350, 100);
		const FPin Tint = LampTint(G, -1350, 250);
		const FPin Switch = InstanceFloat(G, 3, -1350, 400);
		const FPin Lights = CollectionParameter(G, Collection, TEXT("StreetLights"), -1350, 500);
		if (!G.bOk || !Paint.Node || !Tint.Node || !Switch.Node) { return false; }
		Metallic->R = 0.6f;
		Roughness->R = 0.45f;
		const int32 MetalRgb = FindOutputByChannels(Metal, true, true, true, false);
		Linear->A.Connect(MetalRgb == INDEX_NONE ? 0 : MetalRgb, Metal);
		Linear->B.Connect(MetalRgb == INDEX_NONE ? 0 : MetalRgb, Metal);
		G.Connect(Linear, TEXT(""), MP_BaseColor);
		G.Connect(Metallic, TEXT(""), MP_Metallic);
		G.Connect(Roughness, TEXT(""), MP_Roughness);

		TArray<FNamedPin> Inputs;
		Inputs.Add(FNamedPin{ TEXT("Paint"), Paint });
		Inputs.Add(FNamedPin{ TEXT("Tint"), Tint });
		Inputs.Add(FNamedPin{ TEXT("Switch"), Switch });
		Inputs.Add(FNamedPin{ TEXT("Lights"), Lights });
		const FString Code(ANSI_TO_TCHAR(StreetLampGlassCode));
		UMaterialExpressionCustom* Glass = MakeCustom(G, TEXT("Lampioni (vetro)"), *Code, CMOT_Float3, Inputs, -700, 200);
		G.Connect(Glass, TEXT(""), MP_EmissiveColor);
		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  LE STELLE VERE E I PIANETI: M_GeoStars
// ============================================================================

namespace
{
	const TCHAR* StarsMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoStars");
	const TCHAR* StarsMaterialAssetName = TEXT("M_GeoStars");

	/** I nodi Custom: il testo di Sky/StarShader.inl (i test lo compilano come C++). */
#define GEO_STAR_SPRITE(...) #__VA_ARGS__
#define GEO_STAR_GLOW(...)
	const char* StarSpriteCode =
#include "Sky/StarShader.inl"
		;
#undef GEO_STAR_SPRITE
#undef GEO_STAR_GLOW
#define GEO_STAR_SPRITE(...)
#define GEO_STAR_GLOW(...) #__VA_ARGS__
	const char* StarGlowCode =
#include "Sky/StarShader.inl"
		;
#undef GEO_STAR_SPRITE
#undef GEO_STAR_GLOW

	/**
	 * M_GeoStars: le stelle del catalogo e i pianeti (UGeoSkySubsystem), un
	 * quadratino per astro a 150 km che il materiale apre verso la camera.
	 * Unlit, ADDITIVO, due facce, per componenti di istanze; niente nebbia
	 * (a 150 km la nebbia le coprirebbe tutte), "Responsive AA" per i punti
	 * piccoli come un pixel.
	 *
	 *   WorldPosition (senza offset), CameraPositionWS, VertexColor (l'angolo),
	 *   MPC SkyStars, PerInstanceCustomData 3 (la magnitudine)
	 *       --> Custom "Stelle (punto)" --> World Position Offset
	 *   VertexColor, WorldPosition, CameraPositionWS, PerInstanceCustomData
	 *   0..2 (il colore), 3, 4 (la scintillazione), MPC SkyStars, Time
	 *       --> Custom "Stelle (luce)" --> Emissive
	 */
	bool BuildStarsGraph(UMaterial* Material)
	{
		UMaterialParameterCollection* Collection = LoadWeatherCollectionFor(TEXT("M_GeoStars"));
		if (!Collection) { return false; }

		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_Unlit);
		Material->BlendMode = BLEND_Additive;
		Material->TwoSided = true;
		Material->bUsedWithInstancedStaticMeshes = true;
		SetMaterialFlag(Material, TEXT("bUseTranslucencyVertexFog"), false);
		SetMaterialFlag(Material, TEXT("bApplyCloudFogging"), false);
		SetMaterialFlag(Material, TEXT("bEnableResponsiveAA"), true);

		FGraph G{ Material };
		const FPin Corner = VertexPaint4(G, -1350, -500);
		const FPin Rest = TruncatedWorldPosition(G, true, -1350, -400);
		const FPin Pos = TruncatedWorldPosition(G, false, -1350, 100);
		const FPin Cam = TruncatedCameraPosition(G, -1350, -300);
		const FPin Stars = CollectionParameter(G, Collection, TEXT("SkyStars"), -1350, -200);
		const FPin Tint = LampTint(G, -1350, 200);
		const FPin Mag = InstanceFloat(G, 3, -1350, 350);
		const FPin Seed = InstanceFloat(G, 4, -1350, 450);
		UMaterialExpressionTime* Clock = G.Make<UMaterialExpressionTime>(-1350, 550);
		UMaterialExpressionConstant* UuPerMetre = G.Make<UMaterialExpressionConstant>(-1350, 0);
		if (!G.bOk || !Corner.Node || !Rest.Node || !Pos.Node || !Cam.Node || !Tint.Node || !Mag.Node || !Seed.Node) { return false; }
		UuPerMetre->R = static_cast<float>(GeoWorld::Units::MetersToUu);

		TArray<FNamedPin> VertexInputs;
		VertexInputs.Add(FNamedPin{ TEXT("Pos"), Rest });
		VertexInputs.Add(FNamedPin{ TEXT("Cam"), Cam });
		VertexInputs.Add(FNamedPin{ TEXT("Corner"), Corner });
		VertexInputs.Add(FNamedPin{ TEXT("Stars"), Stars });
		VertexInputs.Add(FNamedPin{ TEXT("Mag"), Mag });
		VertexInputs.Add(FNamedPin{ TEXT("UuPerMetre"), FPin{ UuPerMetre, 0 } });
		const FString VertexCode(ANSI_TO_TCHAR(StarSpriteCode));
		UMaterialExpressionCustom* Sprite = MakeCustom(G, TEXT("Stelle (punto)"), *VertexCode, CMOT_Float3, VertexInputs, -700, -400);

		TArray<FNamedPin> PixelInputs;
		PixelInputs.Add(FNamedPin{ TEXT("Corner"), Corner });
		PixelInputs.Add(FNamedPin{ TEXT("Pos"), Pos });
		PixelInputs.Add(FNamedPin{ TEXT("Cam"), Cam });
		PixelInputs.Add(FNamedPin{ TEXT("Tint"), Tint });
		PixelInputs.Add(FNamedPin{ TEXT("Mag"), Mag });
		PixelInputs.Add(FNamedPin{ TEXT("Seed"), Seed });
		PixelInputs.Add(FNamedPin{ TEXT("Stars"), Stars });
		PixelInputs.Add(FNamedPin{ TEXT("Clock"), FPin{ Clock, 0 } });
		const FString PixelCode(ANSI_TO_TCHAR(StarGlowCode));
		UMaterialExpressionCustom* Glow = MakeCustom(G, TEXT("Stelle (luce)"), *PixelCode, CMOT_Float3, PixelInputs, -700, 200);

		G.Connect(Sprite, TEXT(""), MP_WorldPositionOffset);
		G.Connect(Glow, TEXT(""), MP_EmissiveColor);
		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

// ============================================================================
//  LE ENTITA': M_GeoEntity (opaco), M_GeoEntityMasked (tagliato, due facce),
//  M_GeoEntityTranslucent (trasparente, due facce). docs/modelli-design.md.
// ============================================================================

namespace
{
	const TCHAR* EntityMaterialPackagePaths[3] = {
		TEXT("/GeoWorld/Materials/M_GeoEntity"), TEXT("/GeoWorld/Materials/M_GeoEntityMasked"), TEXT("/GeoWorld/Materials/M_GeoEntityTranslucent") };
	const TCHAR* EntityMaterialAssetNames[3] = { TEXT("M_GeoEntity"), TEXT("M_GeoEntityMasked"), TEXT("M_GeoEntityTranslucent") };

	/**
	 * I modelli letti dai file (Models/*.h): il colore e' nei vertici (la
	 * faccia, il vertice, il diffuso del materiale), la texture sopra.
	 *
	 *   VertexColor.RGB al quadrato (sRGB -> lineare) * BaseTexture.RGB * Tint.RGB --> Base Color
	 *   Emissive.RGB * BaseTexture.RGB                                       --> Emissive
	 *   VertexColor.A * BaseTexture.A          --> Opacity Mask (Masked) o Opacity (Translucent)
	 *
	 * BaseTexture di partenza e' il bianco del motore: senza texture resta il
	 * colore dei vertici. Tint serve dopo (il danno annerisce, la selezione
	 * evidenzia).
	 */
	bool BuildEntityGraph(UMaterial* Material, int32 Mode)
	{
		UTexture2D* White = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"), nullptr,
			LOAD_NoWarn | LOAD_Quiet);
		if (!White)
		{
			Report(TEXT("M_GeoEntity: manca /Engine/EngineResources/WhiteSquareTexture."), FColor::Red);
			return false;
		}
		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_DefaultLit);
		Material->BlendMode = Mode == 0 ? BLEND_Opaque : (Mode == 1 ? BLEND_Masked : BLEND_Translucent);
		Material->TwoSided = Mode != 0;
		if (Mode == 1) { Material->OpacityMaskClipValue = 0.5f; }

		FGraph G{ Material };
		UMaterialExpressionVertexColor* Paint = G.Make<UMaterialExpressionVertexColor>(-1200, -300);
		UMaterialExpressionTextureCoordinate* Coordinates = G.Make<UMaterialExpressionTextureCoordinate>(-1400, 50);
		UMaterialExpressionTextureSampleParameter2D* Texture = G.Make<UMaterialExpressionTextureSampleParameter2D>(-1200, 50);
		UMaterialExpressionVectorParameter* Tint = G.Make<UMaterialExpressionVectorParameter>(-1200, 400);
		UMaterialExpressionVectorParameter* Glow = G.Make<UMaterialExpressionVectorParameter>(-1200, 600);
		UMaterialExpressionMultiply* PaintLinear = G.Make<UMaterialExpressionMultiply>(-900, -300);
		UMaterialExpressionMultiply* PaintTexture = G.Make<UMaterialExpressionMultiply>(-700, -150);
		UMaterialExpressionMultiply* Coloured = G.Make<UMaterialExpressionMultiply>(-500, 0);
		UMaterialExpressionMultiply* Emissive = G.Make<UMaterialExpressionMultiply>(-500, 550);
		UMaterialExpressionMultiply* Alpha = G.Make<UMaterialExpressionMultiply>(-500, 300);
		// PBR (glTF): metallo e rugosita' per materiale; i formati vecchi lasciano i default.
		UMaterialExpressionScalarParameter* Roughness = G.Make<UMaterialExpressionScalarParameter>(-500, 150);
		UMaterialExpressionScalarParameter* Metallic = G.Make<UMaterialExpressionScalarParameter>(-500, 230);
		if (!G.bOk) { return false; }
		Roughness->ParameterName = TEXT("Roughness");
		Roughness->DefaultValue = 0.6f;
		Metallic->ParameterName = TEXT("Metallic");
		Metallic->DefaultValue = 0.0f;

		Texture->ParameterName = TEXT("BaseTexture");
		Texture->Texture = White;
		Texture->SamplerType = SAMPLERTYPE_Color;
		Tint->ParameterName = TEXT("Tint");
		Tint->DefaultValue = FLinearColor::White;
		Glow->ParameterName = TEXT("Emissive");
		Glow->DefaultValue = FLinearColor::Black;
		G.Connect(Coordinates, TEXT(""), Texture, TEXT("UVs"));

		const int32 PaintRgb = FindOutputByChannels(Paint, true, true, true, false);
		const int32 PaintA = FindOutputByChannels(Paint, false, false, false, true);
		const int32 TextureRgb = FindOutputByChannels(Texture, true, true, true, false);
		const int32 TextureA = FindOutputByChannels(Texture, false, false, false, true);
		const int32 TintRgb = FindOutputByChannels(Tint, true, true, true, false);
		const int32 GlowRgb = FindOutputByChannels(Glow, true, true, true, false);
		if (PaintRgb == INDEX_NONE || PaintA == INDEX_NONE || TextureRgb == INDEX_NONE || TextureA == INDEX_NONE
			|| TintRgb == INDEX_NONE || GlowRgb == INDEX_NONE)
		{
			Report(TEXT("M_GeoEntity: un'uscita dei nodi non si trova."), FColor::Red);
			return false;
		}
		// I colori dei vertici arrivano sRGB: al quadrato sono (quasi) lineari, come per i lampioni.
		PaintLinear->A.Connect(PaintRgb, Paint);
		PaintLinear->B.Connect(PaintRgb, Paint);
		PaintTexture->A.Connect(0, PaintLinear);
		PaintTexture->B.Connect(TextureRgb, Texture);
		Coloured->A.Connect(0, PaintTexture);
		Coloured->B.Connect(TintRgb, Tint);
		Emissive->A.Connect(GlowRgb, Glow);
		Emissive->B.Connect(TextureRgb, Texture);
		Alpha->A.Connect(PaintA, Paint);
		Alpha->B.Connect(TextureA, Texture);

		G.Connect(Coloured, TEXT(""), MP_BaseColor);
		G.Connect(Emissive, TEXT(""), MP_EmissiveColor);
		G.Connect(Roughness, TEXT(""), MP_Roughness);
		G.Connect(Metallic, TEXT(""), MP_Metallic);
		if (Mode == 1)
		{
			// Il taglio e' fisso a 0,5 nel materiale; la soglia del file (AlphaCutoff di glTF)
			// si ottiene spostando l'alfa: alfa + (0,5 - soglia). IgnoreAlpha = 1 per i
			// materiali OPAQUE a due facce, che usano questo materiale solo per le due facce.
			UMaterialExpressionScalarParameter* Cutoff = G.Make<UMaterialExpressionScalarParameter>(-700, 400);
			UMaterialExpressionScalarParameter* Ignore = G.Make<UMaterialExpressionScalarParameter>(-700, 480);
			UMaterialExpressionMultiply* NegativeCutoff = G.Make<UMaterialExpressionMultiply>(-500, 400);
			UMaterialExpressionAdd* Shift = G.Make<UMaterialExpressionAdd>(-350, 400);
			UMaterialExpressionAdd* Shifted = G.Make<UMaterialExpressionAdd>(-250, 320);
			UMaterialExpressionLinearInterpolate* Mask = G.Make<UMaterialExpressionLinearInterpolate>(-150, 350);
			if (!G.bOk) { return false; }
			Cutoff->ParameterName = TEXT("AlphaCutoff");
			Cutoff->DefaultValue = 0.5f;
			Ignore->ParameterName = TEXT("IgnoreAlpha");
			Ignore->DefaultValue = 0.0f;
			NegativeCutoff->A.Connect(0, Cutoff);
			NegativeCutoff->ConstB = -1.0f;
			Shift->A.Connect(0, NegativeCutoff);
			Shift->ConstB = 0.5f;
			Shifted->A.Connect(0, Alpha);
			Shifted->B.Connect(0, Shift);
			Mask->A.Connect(0, Shifted);
			Mask->ConstB = 1.0f;
			Mask->Alpha.Connect(0, Ignore);
			G.Connect(Mask, TEXT(""), MP_OpacityMask);
		}
		if (Mode == 2) { G.Connect(Alpha, TEXT(""), MP_Opacity); }
		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}

	bool BuildEntityOpaqueGraph(UMaterial* Material) { return BuildEntityGraph(Material, 0); }
	bool BuildEntityMaskedGraph(UMaterial* Material) { return BuildEntityGraph(Material, 1); }
	bool BuildEntityTranslucentGraph(UMaterial* Material) { return BuildEntityGraph(Material, 2); }

	const TCHAR* EffectMaterialPackagePath = TEXT("/GeoWorld/Materials/M_GeoEffect");
	const TCHAR* EffectMaterialAssetName = TEXT("M_GeoEffect");

	/**
	 * Gli sbuffi degli effetti delle entita' (fumo, fuoco, polvere, scarico):
	 * sfere del motore, traslucide, con i bordi morbidi (la Fresnel: dove la
	 * superficie e' di taglio l'opacita' va a zero, e la sfera sembra una
	 * nuvoletta). Il colore illuminato (il fumo e' grigio anche di notte, al
	 * buio) e una luce propria per il fuoco.
	 *
	 *   Colour --> Base Color;  Colour * Glow --> Emissive;  Opacity * (1 - Fresnel) --> Opacity
	 */
	bool BuildEffectGraph(UMaterial* Material)
	{
		Material->MaterialDomain = MD_Surface;
		Material->SetShadingModel(MSM_DefaultLit);
		Material->BlendMode = BLEND_Translucent;
		Material->TwoSided = false;

		FGraph G{ Material };
		UMaterialExpressionVectorParameter* Colour = G.Make<UMaterialExpressionVectorParameter>(-700, -200);
		UMaterialExpressionScalarParameter* Opacity = G.Make<UMaterialExpressionScalarParameter>(-700, 150);
		UMaterialExpressionScalarParameter* Glow = G.Make<UMaterialExpressionScalarParameter>(-700, 0);
		UMaterialExpressionFresnel* Edge = G.Make<UMaterialExpressionFresnel>(-700, 300);
		UMaterialExpressionOneMinus* Inside = G.Make<UMaterialExpressionOneMinus>(-500, 300);
		UMaterialExpressionMultiply* Alpha = G.Make<UMaterialExpressionMultiply>(-300, 200);
		UMaterialExpressionMultiply* Light = G.Make<UMaterialExpressionMultiply>(-300, -50);
		if (!G.bOk) { return false; }
		Colour->ParameterName = TEXT("Colour");
		Colour->DefaultValue = FLinearColor(0.3f, 0.3f, 0.3f);
		Opacity->ParameterName = TEXT("Opacity");
		Opacity->DefaultValue = 0.5f;
		Glow->ParameterName = TEXT("Glow");
		Glow->DefaultValue = 0.0f;
		Edge->Exponent = 2.0f;
		const int32 ColourRgb = FindOutputByChannels(Colour, true, true, true, false);
		if (ColourRgb == INDEX_NONE)
		{
			Report(TEXT("M_GeoEffect: l'uscita RGB del colore non si trova."), FColor::Red);
			return false;
		}
		Inside->Input.Connect(0, Edge);
		Alpha->A.Connect(0, Opacity);
		Alpha->B.Connect(0, Inside);
		Light->A.Connect(ColourRgb, Colour);
		Light->B.Connect(0, Glow);
		G.Connect(Colour, TEXT(""), MP_BaseColor);
		G.Connect(Light, TEXT(""), MP_EmissiveColor);
		G.Connect(Alpha, TEXT(""), MP_Opacity);
		if (!G.bOk) { return false; }
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return true;
	}
}

static FAutoConsoleCommand GeoImageryCreateMaterialCommand(
	TEXT("geo.Imagery.CreateMaterial"),
	TEXT("Costruisce (o RIFA') in /GeoWorld/Materials: M_GeoTerrain (foto e strade dipinte), M_GeoRoad (strade 3D), M_GeoWater e MPC_GeoWater (acqua), MPC_GeoWeather, M_GeoPrecipitation, M_GeoLightning e M_GeoClouds (meteo), M_GeoVegetation (alberi), M_GeoBuilding (edifici), M_GeoNightSky (stelle e luna), M_GeoStars (stelle vere e pianeti), M_GeoStreetLight e M_GeoStreetLamp (lampioni), M_GeoEntity, M_GeoEntityMasked e M_GeoEntityTranslucent (i modelli delle entita'), M_GeoEffect (fumo e fuoco delle entita')."),
	FConsoleCommandDelegate::CreateStatic([]()
	{
		// Il meteo per primo: terreno e strade leggono MPC_GeoWeather (suolo
		// bagnato, neve). Senza, si costruiscono lo stesso, asciutti.
		const bool bWeatherCollection = CreateOrUpdateWeatherCollection() != nullptr;
		const bool bWeatherDefault = CreateOrLoadWeatherDefaultTexture() != nullptr;

		const bool bTerrain = CreateOrRebuildMaterial(MaterialPackagePath, MaterialAssetName, &BuildDrapeGraph);
		const bool bRoad = CreateOrRebuildMaterial(RoadMaterialPackagePath, RoadMaterialAssetName, &BuildRoadGraph);

		// L'acqua: prima la collezione e la texture di riposo, che il
		// materiale referenzia; poi il materiale.
		const bool bWaterAssets = CreateOrUpdateWaveCollection() != nullptr && CreateOrLoadWaterDefaultTexture() != nullptr;
		const bool bWater = bWaterAssets
			&& CreateOrRebuildMaterial(WaterMaterialPackagePath, WaterMaterialAssetName, &BuildWaterGraph);

		const bool bPrecipitation = bWeatherCollection
			&& CreateOrRebuildMaterial(PrecipitationMaterialPackagePath, PrecipitationMaterialAssetName, &BuildPrecipitationGraph);
		const bool bLightning = CreateOrRebuildMaterial(LightningMaterialPackagePath, LightningMaterialAssetName, &BuildLightningGraph);
		const bool bClouds = bWeatherCollection && bWeatherDefault
			&& CreateOrRebuildMaterial(CloudMaterialPackagePath, CloudMaterialAssetName, &BuildCloudGraph);
		const bool bVegetation = bWeatherCollection
			&& CreateOrRebuildMaterial(VegetationMaterialPackagePath, VegetationMaterialAssetName, &BuildVegetationGraph);
		const bool bBuildings = bWeatherCollection
			&& CreateOrRebuildMaterial(BuildingMaterialPackagePath, BuildingMaterialAssetName, &BuildBuildingGraph);
		const bool bNightSky = bWeatherCollection
			&& CreateOrRebuildMaterial(NightSkyMaterialPackagePath, NightSkyMaterialAssetName, &BuildNightSkyGraph);
		const bool bStreetLight = bWeatherCollection
			&& CreateOrRebuildMaterial(StreetLightMaterialPackagePath, StreetLightMaterialAssetName, &BuildStreetLightGraph);
		const bool bStreetLamp = bWeatherCollection
			&& CreateOrRebuildMaterial(StreetLampMaterialPackagePath, StreetLampMaterialAssetName, &BuildStreetLampGraph);
		const bool bStars = bWeatherCollection
			&& CreateOrRebuildMaterial(StarsMaterialPackagePath, StarsMaterialAssetName, &BuildStarsGraph);
		// I modelli delle entita': non leggono il meteo, si fanno sempre.
		const bool bEntities = CreateOrRebuildMaterial(EntityMaterialPackagePaths[0], EntityMaterialAssetNames[0], &BuildEntityOpaqueGraph)
			&& CreateOrRebuildMaterial(EntityMaterialPackagePaths[1], EntityMaterialAssetNames[1], &BuildEntityMaskedGraph)
			&& CreateOrRebuildMaterial(EntityMaterialPackagePaths[2], EntityMaterialAssetNames[2], &BuildEntityTranslucentGraph)
			&& CreateOrRebuildMaterial(EffectMaterialPackagePath, EffectMaterialAssetName, &BuildEffectGraph);

		if (bTerrain && bRoad && bWater && bPrecipitation && bLightning && bClouds && bVegetation && bBuildings && bNightSky
			&& bStreetLight && bStreetLamp && bStars && bEntities)
		{
			Report(TEXT("Materiali pronti. Riavvia il Play (o rilancia geo.Roads.Demo / geo.Water.Demo)."));
		}
		if (!bPrecipitation)
		{
			Report(TEXT("M_GeoPrecipitation non fatto: niente pioggia ne' neve a schermo. Output Log (LogGeoWorld) e docs/meteo-verifica.md"),
				FColor::Red);
		}
		if (!bLightning)
		{
			Report(TEXT("M_GeoLightning non fatto: i fulmini illuminano, ma il canale non si vede. Output Log (LogGeoWorld)"),
				FColor::Red);
		}
		if (!bClouds)
		{
			Report(TEXT("M_GeoClouds non fatto: niente nuvole. Output Log (LogGeoWorld) e docs/meteo-verifica.md"), FColor::Red);
		}
		if (!bVegetation)
		{
			Report(TEXT("M_GeoVegetation non fatto: gli alberi restano grigi e fermi. Output Log (LogGeoWorld) e docs/vegetazione-verifica.md"),
				FColor::Red);
		}
		if (!bNightSky)
		{
			Report(TEXT("M_GeoNightSky non fatto: di notte niente stelle ne' luna. Output Log (LogGeoWorld) e docs/cielo-verifica.md"),
				FColor::Red);
		}
		if (!bStars)
		{
			Report(TEXT("M_GeoStars non fatto: niente stelle vere ne' pianeti (restano le stelle finte). Output Log (LogGeoWorld) e docs/cielo-verifica.md"),
				FColor::Red);
		}
		if (!bStreetLight || !bStreetLamp)
		{
			Report(TEXT("M_GeoStreetLight o M_GeoStreetLamp non fatti: di notte niente punti luce (o pali grigi). Output Log (LogGeoWorld) e docs/lampioni-verifica.md"),
				FColor::Red);
		}
		if (!bEntities)
		{
			Report(TEXT("M_GeoEntity (o Masked, Translucent, M_GeoEffect) non fatto: i modelli delle entita' restano grigi, senza texture, e il fumo e' opaco. Output Log (LogGeoWorld) e docs/modelli-verifica.md"),
				FColor::Red);
		}
		if (!bBuildings)
		{
			Report(TEXT("M_GeoBuilding non fatto: edifici grigi, senza finestre. Output Log (LogGeoWorld) e docs/edifici-verifica.md"),
				FColor::Red);
		}
		if (!bTerrain)
		{
			Report(TEXT("M_GeoTerrain non fatto: puoi costruirlo a mano, docs/fase6-verifica.md"), FColor::Red);
		}
		if (!bWater)
		{
			Report(TEXT("M_GeoWater non fatto: guarda l'Output Log (categoria LogGeoWorld) e docs/fase9-verifica.md"),
				FColor::Red);
		}
	}));

#endif  // WITH_EDITOR
