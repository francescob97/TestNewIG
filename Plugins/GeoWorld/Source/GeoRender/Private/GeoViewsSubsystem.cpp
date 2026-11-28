#include "GeoViewsSubsystem.h"

#include "GeoCoreModule.h"
#include "GeoPositionHudSubsystem.h"
#include "Georeference/GeoreferenceSubsystem.h"
#include "Lod/GeoQuadtreeSubsystem.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Engine/Engine.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Styling/SlateBrush.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/SWindow.h"

using GeoWorld::Quadtree::FViewParameters;
namespace GeoViewChannels = GeoWorld::Views;

namespace
{
	/** La rotazione di un canale rispetto all'occhio: imbardata a destra, beccheggio in su, rollio a destra (come FRotator). */
	FQuat GeoViewsChannelRotation(const GeoViewChannels::FChannel& Channel)
	{
		return FRotator(Channel.Pitch, Channel.Yaw, Channel.Roll).Quaternion();
	}

	/** La matrice dello strato puro come FMatrix: le stesse righe (vettori riga, come Unreal). */
	FMatrix GeoViewsToMatrix(const GeoViewChannels::FMatrix4& P)
	{
		return FMatrix(
			FPlane(P.M[0][0], P.M[0][1], P.M[0][2], P.M[0][3]),
			FPlane(P.M[1][0], P.M[1][1], P.M[1][2], P.M[1][3]),
			FPlane(P.M[2][0], P.M[2][1], P.M[2][2], P.M[2][3]),
			FPlane(P.M[3][0], P.M[3][1], P.M[3][2], P.M[3][3]));
	}

	const TCHAR* GeoViewsMountName(EGeoViewMount Mount)
	{
		switch (Mount)
		{
		case EGeoViewMount::Occhio: return TEXT("segue la camera");
		case EGeoViewMount::Mondo: return TEXT("posa dall'esterno");
		case EGeoViewMount::Geo: return TEXT("punto fisso");
		}
		return TEXT("?");
	}
}

// ============================================================================
//  Ciclo di vita
// ============================================================================

bool UGeoViewsSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) { return false; }
	// Solo nel gioco e nel Play: nell'editor fermo una finestra in piu' per vista non serve a nessuno.
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
}

void UGeoViewsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UGeoQuadtreeSubsystem>();
	if (UGeoQuadtreeSubsystem* Lod = GetWorld()->GetSubsystem<UGeoQuadtreeSubsystem>())
	{
		LodSubsystem = Lod;
		TWeakObjectPtr<UGeoViewsSubsystem> WeakThis(this);
		Lod->SetExtraViewsProvider([WeakThis](const FViewParameters& Main, std::vector<FViewParameters>& InOutViews)
		{
			if (const UGeoViewsSubsystem* Self = WeakThis.Get()) { Self->AppendSelectionViews(Main, InOutViews); }
		});
	}

	// Una riga nel riquadro della posizione, solo se ci sono viste.
	HudHandle = UGeoPositionHudSubsystem::ExtraLines().AddWeakLambda(this,
		[this](const UWorld* World, const FVector& /*ViewLocation*/, FGeoHudLines& Lines)
	{
		if (World != GetWorld() || Slots.Num() == 0) { return; }
		int32 Windows = 0;
		for (const FGeoViewSlot& Slot : Slots) { if (Slot.Window.IsValid()) { ++Windows; } }
		Lines.Add(TPair<FString, FString>(TEXT("Viste"),
			FString::Printf(TEXT("%d in piu' (%d in finestra)%s"), Slots.Num(), Windows, bLodEnabled ? TEXT("") : TEXT(", fuori dal LOD"))));
	});
}

void UGeoViewsSubsystem::Deinitialize()
{
	if (UGeoQuadtreeSubsystem* Lod = LodSubsystem.Get()) { Lod->ClearExtraViewsProvider(); }
	LodSubsystem.Reset();
	UGeoPositionHudSubsystem::ExtraLines().Remove(HudHandle);
	HudHandle.Reset();
	for (FGeoViewSlot& Slot : Slots) { DestroySlot(Slot); }
	Slots.Empty();
	if (Rig) { Rig->Destroy(); }
	Rig = nullptr;
	Super::Deinitialize();
}

TStatId UGeoViewsSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UGeoViewsSubsystem, STATGROUP_Tickables);
}

// ============================================================================
//  Creare e togliere
// ============================================================================

FGeoViewSlot* UGeoViewsSubsystem::Find(FName Name)
{
	return Slots.FindByPredicate([Name](const FGeoViewSlot& Slot) { return Slot.Name == Name; });
}

const FGeoViewSlot* UGeoViewsSubsystem::Find(FName Name) const
{
	return Slots.FindByPredicate([Name](const FGeoViewSlot& Slot) { return Slot.Name == Name; });
}

bool UGeoViewsSubsystem::EnsureRig()
{
	if (IsValid(Rig)) { return true; }
	UWorld* World = GetWorld();
	if (!World) { return false; }
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.ObjectFlags |= RF_Transient;
	Rig = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParameters);
	if (!Rig) { return false; }
	USceneComponent* Root = NewObject<USceneComponent>(Rig, TEXT("Radice"));
	Rig->SetRootComponent(Root);
	Root->RegisterComponent();
#if WITH_EDITOR
	Rig->SetActorLabel(TEXT("GeoWorld Viste"));
#endif
	return true;
}

bool UGeoViewsSubsystem::AddView(FName Name, const GeoViewChannels::FChannel& Channel, EGeoViewMount Mount, bool bWindow, const FString& Owner)
{
	if (Name.IsNone()) { return false; }
	RemoveView(Name);
	if (Slots.Num() >= MaxViews || !EnsureRig()) { return false; }

	FGeoViewSlot& Slot = Slots.AddDefaulted_GetRef();
	Slot.Name = Name;
	Slot.Channel = Channel;
	Slot.Channel.Name = TCHAR_TO_UTF8(*Name.ToString());
	Slot.Channel.Width = FMath::Clamp(Channel.Width, 16, 8192);
	Slot.Channel.Height = FMath::Clamp(Channel.Height, 16, 8192);
	Slot.Mount = Mount;
	Slot.Owner = Owner;
	ConfigureCapture(Slot);
	if (bWindow) { OpenWindow(Slot, nullptr, nullptr, false); }
	return Slot.Capture != nullptr;
}

void UGeoViewsSubsystem::ConfigureCapture(FGeoViewSlot& Slot)
{
	// La texture: lineare a 16 bit, e la cattura "con la curva dei toni, in
	// lineare" (SCS_FinalToneCurveHDR). Lineare dentro e lineare fuori: chi la
	// mostra (Slate, un materiale) fa la sua correzione gamma una volta sola.
	// Con un 8 bit e SCS_FinalColorLDR la gamma si applicherebbe due volte o
	// nessuna, secondo il formato: i colori sbiaditi delle catture in UMG.
	UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(this);
	Target->ClearColor = FLinearColor::Black;
	Target->InitCustomFormat(Slot.Channel.Width, Slot.Channel.Height, PF_FloatRGBA, true);
	Target->UpdateResourceImmediate(true);

	USceneCaptureComponent2D* Capture = NewObject<USceneCaptureComponent2D>(Rig);
	Capture->SetupAttachment(Rig->GetRootComponent());
	Capture->SetUsingAbsoluteLocation(true);
	Capture->SetUsingAbsoluteRotation(true);
	Capture->SetUsingAbsoluteScale(true);
	Capture->TextureTarget = Target;
	Capture->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
	// Accesa dal tick quando la vista ha una posa (prima guarderebbe dall'origine del mondo).
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	// Lo stato fra un frame e l'altro (l'anti-aliasing temporale, l'esposizione
	// automatica) resta: senza, ogni frame ripartirebbe da zero e tremolerebbe.
	Capture->bAlwaysPersistRenderingState = true;
	Capture->RegisterComponent();
	Rig->AddInstanceComponent(Capture);

	Slot.Capture = Capture;
	Slot.Target = Target;
	ApplyProjection(Slot);
	ApplyExposureTo(Slot);
}

void UGeoViewsSubsystem::ApplyProjection(FGeoViewSlot& Slot) const
{
	if (!Slot.Capture) { return; }
	// Sempre la matrice nostra, anche per un frustum simmetrico: cosi' anche i
	// gradi che non tornano con i pixel (60 x 40 su 1920 x 1080) si rispettano
	// esattamente, come la vista che sceglie le tile.
	Slot.Capture->bUseCustomProjectionMatrix = true;
	Slot.Capture->CustomProjectionMatrix = GeoViewsToMatrix(GeoViewChannels::OffAxisProjection(Slot.Channel.Frustum, NearClipUu));
	Slot.Capture->FOVAngle = static_cast<float>(FMath::Clamp(Slot.Channel.Frustum.HorizontalFov(), 1.0, 170.0));
}

void UGeoViewsSubsystem::ApplyExposureTo(FGeoViewSlot& Slot) const
{
	if (!Slot.Capture) { return; }
	// Un EV100 fisso: minimo e massimo dell'esposizione automatica uguali (con
	// "Extend default luminance range", di serie in UE5, sono in EV100).
	FPostProcessSettings& Post = Slot.Capture->PostProcessSettings;
	Post.bOverride_AutoExposureMinBrightness = !bExposureAuto;
	Post.bOverride_AutoExposureMaxBrightness = !bExposureAuto;
	Post.AutoExposureMinBrightness = static_cast<float>(ExposureEv100);
	Post.AutoExposureMaxBrightness = static_cast<float>(ExposureEv100);
	Slot.Capture->PostProcessBlendWeight = 1.0f;
}

void UGeoViewsSubsystem::SetExposure(bool bAuto, double Ev100)
{
	bExposureAuto = bAuto;
	ExposureEv100 = FMath::Clamp(Ev100, -10.0, 20.0);
	for (FGeoViewSlot& Slot : Slots) { ApplyExposureTo(Slot); }
}

bool UGeoViewsSubsystem::RemoveView(FName Name)
{
	const int32 Index = Slots.IndexOfByPredicate([Name](const FGeoViewSlot& Slot) { return Slot.Name == Name; });
	if (Index == INDEX_NONE) { return false; }
	DestroySlot(Slots[Index]);
	Slots.RemoveAt(Index);
	return true;
}

int32 UGeoViewsSubsystem::RemoveViews(const FString* Owner)
{
	int32 Removed = 0;
	for (int32 Index = Slots.Num() - 1; Index >= 0; --Index)
	{
		if (Owner && Slots[Index].Owner != *Owner) { continue; }
		DestroySlot(Slots[Index]);
		Slots.RemoveAt(Index);
		++Removed;
	}
	return Removed;
}

TArray<FName> UGeoViewsSubsystem::GetViewNames(const FString& Owner) const
{
	TArray<FName> Names;
	for (const FGeoViewSlot& Slot : Slots)
	{
		if (Slot.Owner == Owner) { Names.Add(Slot.Name); }
	}
	return Names;
}

void UGeoViewsSubsystem::DestroySlot(FGeoViewSlot& Slot)
{
	CloseWindowOf(Slot);
	if (Slot.Capture)
	{
		Slot.Capture->TextureTarget = nullptr;
		if (Rig) { Rig->RemoveInstanceComponent(Slot.Capture); }
		Slot.Capture->DestroyComponent();
	}
	Slot.Capture = nullptr;
	Slot.Target = nullptr;
	Slot.Brush.Reset();
}

int32 UGeoViewsSubsystem::AddSideBySide(int32 Count, double TotalHorizontalDeg, double VerticalDeg, int32 Width, int32 Height)
{
	// Un insieme nuovo sostituisce il vecchio, anche se aveva piu' canali.
	for (int32 Index = 1; Index <= MaxViews; ++Index) { RemoveView(FName(*FString::Printf(TEXT("Canale%d"), Index))); }
	const std::vector<GeoViewChannels::FChannel> Channels = GeoViewChannels::SideBySide(
		FMath::Clamp(Count, 1, MaxViews), FMath::Clamp(TotalHorizontalDeg, 1.0, 360.0), FMath::Clamp(VerticalDeg, 1.0, 170.0), Width, Height);
	int32 Made = 0;
	for (size_t Index = 0; Index < Channels.size(); ++Index)
	{
		const FName Name(*FString::Printf(TEXT("Canale%d"), static_cast<int32>(Index) + 1));
		if (!AddView(Name, Channels[Index], EGeoViewMount::Occhio, true)) { break; }
		++Made;
	}
	return Made;
}

bool UGeoViewsSubsystem::AddEyeView(FName Name, float YawDeg, float PitchDeg, float RollDeg, float HorizontalFovDeg, int32 Width, int32 Height,
	bool bMirrorImage, bool bWindow)
{
	GeoViewChannels::FChannel Channel;
	Channel.Yaw = YawDeg;
	Channel.Pitch = PitchDeg;
	Channel.Roll = RollDeg;
	Channel.Width = Width;
	Channel.Height = Height;
	Channel.bMirror = bMirrorImage;
	Channel.Frustum = GeoViewChannels::SymmetricFrustum(FMath::Clamp(HorizontalFovDeg, 1.0f, 170.0f),
		static_cast<double>(FMath::Max(Width, 1)) / FMath::Max(Height, 1));
	return AddView(Name, Channel, EGeoViewMount::Occhio, bWindow);
}

UTextureRenderTarget2D* UGeoViewsSubsystem::GetViewTexture(FName Name) const
{
	const FGeoViewSlot* Slot = Find(Name);
	return Slot ? Slot->Target.Get() : nullptr;
}

// ============================================================================
//  Cambiare una vista
// ============================================================================

bool UGeoViewsSubsystem::SetViewWorldPose(FName Name, const FVector& Location, const FQuat& Rotation)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	Slot->Mount = EGeoViewMount::Mondo;
	Slot->WorldLocation = Location;
	Slot->WorldRotation = Rotation;
	Slot->bHasWorldPose = true;
	return true;
}

bool UGeoViewsSubsystem::SetViewGeoPose(FName Name, double LatDeg, double LonDeg, double HeightM, double HeadingDeg, double PitchDeg, double RollDeg)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	Slot->Mount = EGeoViewMount::Geo;
	Slot->GeoLatDeg = FMath::Clamp(LatDeg, -90.0, 90.0);
	Slot->GeoLonDeg = LonDeg;
	Slot->GeoHeightM = HeightM;
	Slot->GeoHeadingDeg = HeadingDeg;
	Slot->GeoPitchDeg = PitchDeg;
	Slot->GeoRollDeg = RollDeg;
	return true;
}

bool UGeoViewsSubsystem::SetViewEye(FName Name)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	Slot->Mount = EGeoViewMount::Occhio;
	return true;
}

bool UGeoViewsSubsystem::SetViewChannel(FName Name, const GeoViewChannels::FChannel& Channel)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	const int32 Width = FMath::Clamp(Channel.Width, 16, 8192), Height = FMath::Clamp(Channel.Height, 16, 8192);
	const bool bResize = Width != Slot->Channel.Width || Height != Slot->Channel.Height;
	const std::string KeptName = Slot->Channel.Name;
	Slot->Channel = Channel;
	Slot->Channel.Name = KeptName;
	Slot->Channel.Width = Width;
	Slot->Channel.Height = Height;
	if (bResize && Slot->Target)
	{
		Slot->Target->ResizeTarget(Width, Height);
		if (Slot->Brush) { Slot->Brush->ImageSize = FVector2D(Width, Height); }
	}
	ApplyProjection(*Slot);
	ApplyMirror(*Slot);
	return true;
}

bool UGeoViewsSubsystem::SetViewMirror(FName Name, bool bHorizontal, bool bVertical)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	if (Slot->Channel.bMirror == bHorizontal && Slot->bMirrorVertical == bVertical) { return true; }
	Slot->Channel.bMirror = bHorizontal;
	Slot->bMirrorVertical = bVertical;
	ApplyMirror(*Slot);
	return true;
}

bool UGeoViewsSubsystem::SetViewAffectsLod(FName Name, bool bAffects)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	Slot->bAffectsLod = bAffects;
	return true;
}

// ============================================================================
//  Le finestre
// ============================================================================

void UGeoViewsSubsystem::ApplyMirror(FGeoViewSlot& Slot) const
{
	if (!Slot.Image.IsValid()) { return; }
	// Lo specchio gira l'IMMAGINE, non la proiezione: una proiezione con x
	// girata invertirebbe anche l'ordine dei triangoli, e il motore
	// scarterebbe le facce sbagliate.
	Slot.Image->SetRenderTransformPivot(FVector2D(0.5, 0.5));
	Slot.Image->SetRenderTransform(FSlateRenderTransform(FScale2D(Slot.Channel.bMirror ? -1.0f : 1.0f, Slot.bMirrorVertical ? -1.0f : 1.0f)));
}

void UGeoViewsSubsystem::OpenWindow(FGeoViewSlot& Slot, const FVector2D* Position, const FVector2D* Size, bool bBorderless)
{
	if (!FSlateApplication::IsInitialized() || !Slot.Target) { return; }
	CloseWindowOf(Slot);

	if (!Slot.Brush.IsValid()) { Slot.Brush = MakeShared<FSlateBrush>(); }
	Slot.Brush->SetResourceObject(Slot.Target);
	Slot.Brush->ImageSize = FVector2D(Slot.Channel.Width, Slot.Channel.Height);
	Slot.Brush->DrawAs = ESlateBrushDrawType::Image;

	// Di serie la finestra e' grande come i pixel della vista, ma non piu' di 960 di larghezza.
	FVector2D ClientSize(Slot.Channel.Width, Slot.Channel.Height);
	if (Size) { ClientSize = *Size; }
	else if (ClientSize.X > 960.0) { ClientSize *= 960.0 / ClientSize.X; }

	const FName ViewName = Slot.Name;
	TWeakObjectPtr<UGeoViewsSubsystem> WeakThis(this);
	TSharedRef<SWindow> Window = SNew(SWindow)
		.Title(FText::FromString(FString::Printf(TEXT("GeoWorld - %s"), *Slot.Name.ToString())))
		.ClientSize(ClientSize)
		.ScreenPosition(Position ? *Position : FVector2D::ZeroVector)
		.AutoCenter(Position ? EAutoCenter::None : EAutoCenter::PreferredWorkArea)
		.SizingRule(ESizingRule::UserSized)
		.CreateTitleBar(!bBorderless)
		.HasCloseButton(!bBorderless)
		.SupportsMaximize(!bBorderless)
		.SupportsMinimize(!bBorderless)
		.FocusWhenFirstShown(false)
		[
			SAssignNew(Slot.Image, SImage).Image(Slot.Brush.Get())
		];
	Window->SetOnWindowClosed(FOnWindowClosed::CreateLambda([WeakThis, ViewName](const TSharedRef<SWindow>&)
	{
		if (UGeoViewsSubsystem* Self = WeakThis.Get()) { Self->OnWindowClosedByUser(ViewName); }
	}));
	FSlateApplication::Get().AddWindow(Window, true);
	Slot.Window = Window;
	Slot.bPaused = false;
	ApplyMirror(Slot);
}

void UGeoViewsSubsystem::CloseWindowOf(FGeoViewSlot& Slot)
{
	if (Slot.Window.IsValid())
	{
		// Prima si stacca il delegato: chiusa da noi non e' "chiusa dall'utente".
		Slot.Window->SetOnWindowClosed(FOnWindowClosed());
		if (FSlateApplication::IsInitialized()) { FSlateApplication::Get().RequestDestroyWindow(Slot.Window.ToSharedRef()); }
	}
	Slot.Window.Reset();
	Slot.Image.Reset();
}

void UGeoViewsSubsystem::OnWindowClosedByUser(FName Name)
{
	// Chi chiude la finestra non vuole piu' pagare la vista: la cattura si
	// ferma, ma la vista resta (geo.Views.Window la riapre; CIGI non la rifa').
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return; }
	Slot->Window.Reset();
	Slot->Image.Reset();
	Slot->bPaused = true;
	if (Slot->Capture) { Slot->Capture->bCaptureEveryFrame = false; }
}

bool UGeoViewsSubsystem::SetViewWindow(FName Name, int32 X, int32 Y, int32 Width, int32 Height, bool bBorderless)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	const FVector2D Position(X, Y);
	const FVector2D Size(FMath::Max(Width, 16), FMath::Max(Height, 16));
	OpenWindow(*Slot, &Position, Width > 0 && Height > 0 ? &Size : nullptr, bBorderless);
	return Slot->Window.IsValid();
}

bool UGeoViewsSubsystem::CloseViewWindow(FName Name)
{
	FGeoViewSlot* Slot = Find(Name);
	if (!Slot) { return false; }
	CloseWindowOf(*Slot);
	return true;
}

// ============================================================================
//  Ogni frame: le pose
// ============================================================================

void UGeoViewsSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Slots.Num() == 0) { return; }

	// L'occhio e' la vista attiva, la stessa che usa il LOD: il PlayerCameraManager
	// la calcola prima dei tick degli oggetti come questo, quindi i canali
	// hanno la posa della vista principale di QUESTO frame e i bordi combaciano.
	UWorld* World = GetWorld();
	UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	UGeoreferenceSubsystem::FActiveViewInfo Info;
	const bool bHaveEye = Georeference && Georeference->GetActiveViewInfo(Info);
	const FGeoreferenceSnapshot Snapshot = Georeference ? Georeference->GetSnapshot() : FGeoreferenceSnapshot();
	const FQuat EyeRotation = Info.Rotation.Quaternion();
	for (FGeoViewSlot& Slot : Slots)
	{
		UpdatePose(Slot, bHaveEye, Info.Location, EyeRotation, Georeference ? &Snapshot : nullptr);
		// Senza una posa (l'entita' di CIGI non c'e' ancora) la cattura guarderebbe
		// dall'origine del mondo: si aspetta. Ferma resta ferma. Se la posa manca
		// per un frame, resta l'ultima.
		if (Slot.Capture) { Slot.Capture->bCaptureEveryFrame = !Slot.bPaused && Slot.bHasCurrentPose; }
	}
}

bool UGeoViewsSubsystem::UpdatePose(FGeoViewSlot& Slot, bool bHaveEye, const FVector& EyeLocation, const FQuat& EyeRotation,
	const FGeoreferenceSnapshot* Snapshot)
{
	if (!Slot.Capture) { return false; }
	FVector BaseLocation;
	FQuat BaseRotation;
	switch (Slot.Mount)
	{
	case EGeoViewMount::Occhio:
		if (!bHaveEye) { return false; }
		BaseLocation = EyeLocation;
		BaseRotation = EyeRotation;
		break;
	case EGeoViewMount::Mondo:
		if (!Slot.bHasWorldPose) { return false; }
		BaseLocation = Slot.WorldLocation;
		BaseRotation = Slot.WorldRotation;
		break;
	case EGeoViewMount::Geo:
	{
		if (!Snapshot) { return false; }
		// Gli assi locali: x a nord, y a est, z in alto (GetLocalNeuRotation);
		// la rotta e' un'imbardata da nord verso est, come in Unreal.
		const GeoWorld::Core::FGeodetic Where = GeoWorld::Core::FGeodetic::FromDegrees(Slot.GeoLatDeg, Slot.GeoLonDeg, Slot.GeoHeightM);
		BaseLocation = Snapshot->GeodeticToUnreal(Where);
		BaseRotation = Snapshot->GetLocalNeuRotation(Where) * FRotator(Slot.GeoPitchDeg, Slot.GeoHeadingDeg, Slot.GeoRollDeg).Quaternion();
		break;
	}
	default:
		return false;
	}
	// In ogni modo il canale si gira rispetto alla base (a zero per CIGI).
	Slot.CurrentLocation = BaseLocation;
	Slot.CurrentRotation = BaseRotation * GeoViewsChannelRotation(Slot.Channel);
	Slot.bHasCurrentPose = true;
	Slot.Capture->SetWorldLocationAndRotation(Slot.CurrentLocation, Slot.CurrentRotation);
	return true;
}

void UGeoViewsSubsystem::AppendSelectionViews(const FViewParameters& Main, std::vector<FViewParameters>& InOutViews) const
{
	if (!bLodEnabled || Slots.Num() == 0) { return; }
	const UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	const FGeoreferenceSnapshot Snapshot = Georeference ? Georeference->GetSnapshot() : FGeoreferenceSnapshot();
	for (const FGeoViewSlot& Slot : Slots)
	{
		// Una vista ferma (la finestra chiusa) non disegna: non chiede tile.
		if (!Slot.bAffectsLod || !Slot.Capture || Slot.bPaused) { continue; }
		if (Slot.Mount == EGeoViewMount::Occhio)
		{
			// Dall'occhio della selezione stessa: anche a vista congelata i canali la seguono.
			InOutViews.push_back(GeoViewChannels::ChannelSelectionView(Main, Slot.Channel));
			continue;
		}
		if (!Slot.bHasCurrentPose || !Georeference) { continue; }
		InOutViews.push_back(GeoViewChannels::SelectionViewAt(Main,
			Snapshot.UnrealToEcef(Slot.CurrentLocation),
			Snapshot.UnrealDirectionToEcef(Slot.CurrentRotation.GetAxisX()),
			Snapshot.UnrealDirectionToEcef(Slot.CurrentRotation.GetAxisY()),
			Snapshot.UnrealDirectionToEcef(Slot.CurrentRotation.GetAxisZ()),
			Slot.Channel.Frustum, Slot.Channel.Height));
	}
}

// ============================================================================
//  Diagnostica
// ============================================================================

TArray<FString> UGeoViewsSubsystem::DescribeViews() const
{
	TArray<FString> Lines;
	if (Slots.Num() == 0)
	{
		Lines.Add(TEXT("Nessuna vista in piu'. geo.Views.Channels 3 180 40, geo.Views.Mirror, geo.Views.Add <nome> <imbardata>..."));
		return Lines;
	}
	Lines.Add(FString::Printf(TEXT("%d viste in piu' (al massimo %d); terreno: %s; esposizione: %s"), Slots.Num(), MaxViews,
		bLodEnabled ? TEXT("le vede tutte") : TEXT("solo la principale (geo.Views.Lod 1)"),
		bExposureAuto ? TEXT("automatica per vista") : *FString::Printf(TEXT("EV100 %.1f per tutte"), ExposureEv100)));
	for (const FGeoViewSlot& Slot : Slots)
	{
		const GeoViewChannels::FFrustumAngles& F = Slot.Channel.Frustum;
		Lines.Add(FString::Printf(TEXT("  %s%s: %s, imbardata %.1f beccheggio %.1f rollio %.1f, campo %.1f x %.1f%s, %dx%d%s%s%s%s"),
			*Slot.Name.ToString(), Slot.Owner.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *Slot.Owner),
			GeoViewsMountName(Slot.Mount), Slot.Channel.Yaw, Slot.Channel.Pitch, Slot.Channel.Roll, F.HorizontalFov(), F.VerticalFov(),
			F.IsSymmetric() ? TEXT("") : *FString::Printf(TEXT(" (fuori asse: %.1f..%.1f, %.1f..%.1f)"), F.Left, F.Right, F.Bottom, F.Top),
			Slot.Channel.Width, Slot.Channel.Height,
			Slot.Channel.bMirror || Slot.bMirrorVertical ? TEXT(", specchio") : TEXT(""),
			Slot.Window.IsValid() ? TEXT(", finestra") : TEXT(""),
			Slot.bPaused ? TEXT(", FERMA (finestra chiusa)") : (Slot.bHasCurrentPose ? TEXT("") : TEXT(", in attesa della posa")),
			Slot.bAffectsLod ? TEXT("") : TEXT(", fuori dal LOD")));
	}
	return Lines;
}

// ============================================================================
//  Comandi
// ============================================================================

namespace GeoViewsConsole
{
	static UGeoViewsSubsystem* Get(UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = World ? World->GetSubsystem<UGeoViewsSubsystem>() : nullptr;
		if (!Subsystem)
		{
			UE_LOG(LogGeoWorld, Warning, TEXT("Le viste esistono solo nel Play (o nel gioco)."));
			if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 8.0f, FColor::Yellow, TEXT("Le viste esistono solo nel Play (o nel gioco).")); }
		}
		return Subsystem;
	}

	static void Report(const FString& Message, const FColor& Colour = FColor::Cyan)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 10.0f, Colour, Message); }
	}

	static double Number(const TArray<FString>& Args, int32 Index, double Default)
	{
		return Args.IsValidIndex(Index) ? FCString::Atod(*Args[Index]) : Default;
	}

	static void ReportResult(bool bDone, const FString& Done, const FString& Name)
	{
		Report(bDone ? Done : FString::Printf(TEXT("Nessuna vista '%s' (geo.Views.List), o troppe viste."), *Name), bDone ? FColor::Cyan : FColor::Yellow);
	}
}

// --- geo.Views.List -----------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoViewsListCommand(
	TEXT("geo.Views.List"),
	TEXT("geo.Views.List - le viste in piu': dove stanno, il campo, i pixel, la finestra."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		if (UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World))
		{
			for (const FString& Line : Subsystem->DescribeViews()) { GeoViewsConsole::Report(Line, FColor::White); }
		}
	}));

// --- geo.Views.Add ------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsAddCommand(
	TEXT("geo.Views.Add"),
	TEXT("geo.Views.Add <nome> <imbardata> [beccheggio] [rollio] [campo=60] [larghezza=1280] [altezza=720] - una vista che segue la camera, girata, in una finestra."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		if (Args.Num() < 2) { GeoViewsConsole::Report(TEXT("Uso: geo.Views.Add <nome> <imbardata> [beccheggio] [rollio] [campo] [larghezza] [altezza]"), FColor::Yellow); return; }
		const bool bDone = Subsystem->AddEyeView(FName(*Args[0]), GeoViewsConsole::Number(Args, 1, 0.0), GeoViewsConsole::Number(Args, 2, 0.0),
			GeoViewsConsole::Number(Args, 3, 0.0), GeoViewsConsole::Number(Args, 4, 60.0),
			static_cast<int32>(GeoViewsConsole::Number(Args, 5, 1280.0)), static_cast<int32>(GeoViewsConsole::Number(Args, 6, 720.0)), false, true);
		GeoViewsConsole::ReportResult(bDone, FString::Printf(TEXT("Vista '%s' aperta."), *Args[0]), Args[0]);
	}));

// --- geo.Views.OffAxis --------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsOffAxisCommand(
	TEXT("geo.Views.OffAxis"),
	TEXT("geo.Views.OffAxis <nome> <imbardata> <beccheggio> <rollio> <sinistra> <destra> <basso> <alto> [larghezza] [altezza] - un frustum fuori asse (gradi, sinistra e basso negativi)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		if (Args.Num() < 8) { GeoViewsConsole::Report(TEXT("Uso: geo.Views.OffAxis <nome> <imbardata> <beccheggio> <rollio> <sinistra> <destra> <basso> <alto> [larghezza] [altezza]"), FColor::Yellow); return; }
		GeoViewChannels::FChannel Channel;
		Channel.Yaw = GeoViewsConsole::Number(Args, 1, 0.0);
		Channel.Pitch = GeoViewsConsole::Number(Args, 2, 0.0);
		Channel.Roll = GeoViewsConsole::Number(Args, 3, 0.0);
		Channel.Frustum.Left = GeoViewsConsole::Number(Args, 4, -30.0);
		Channel.Frustum.Right = GeoViewsConsole::Number(Args, 5, 30.0);
		Channel.Frustum.Bottom = GeoViewsConsole::Number(Args, 6, -20.0);
		Channel.Frustum.Top = GeoViewsConsole::Number(Args, 7, 20.0);
		if (Channel.Frustum.Right - Channel.Frustum.Left < 1.0 || Channel.Frustum.Top - Channel.Frustum.Bottom < 1.0
			|| FMath::Max(FMath::Abs(Channel.Frustum.Left), FMath::Abs(Channel.Frustum.Right)) >= 89.0
			|| FMath::Max(FMath::Abs(Channel.Frustum.Bottom), FMath::Abs(Channel.Frustum.Top)) >= 89.0)
		{
			GeoViewsConsole::Report(TEXT("Il frustum vuole sinistra < destra, basso < alto, e ogni angolo sotto gli 89 gradi."), FColor::Yellow);
			return;
		}
		// I pixel di serie: quadrati, 1280 di larghezza.
		const double Ratio = (FMath::Tan(FMath::DegreesToRadians(Channel.Frustum.Top)) - FMath::Tan(FMath::DegreesToRadians(Channel.Frustum.Bottom)))
			/ (FMath::Tan(FMath::DegreesToRadians(Channel.Frustum.Right)) - FMath::Tan(FMath::DegreesToRadians(Channel.Frustum.Left)));
		Channel.Width = static_cast<int32>(GeoViewsConsole::Number(Args, 8, 1280.0));
		Channel.Height = static_cast<int32>(GeoViewsConsole::Number(Args, 9, FMath::RoundToDouble(Channel.Width * Ratio)));
		const bool bDone = Subsystem->AddView(FName(*Args[0]), Channel, EGeoViewMount::Occhio, true);
		GeoViewsConsole::ReportResult(bDone, FString::Printf(TEXT("Vista fuori asse '%s' aperta (%dx%d)."), *Args[0], Channel.Width, Channel.Height), Args[0]);
	}));

// --- geo.Views.Channels -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsChannelsCommand(
	TEXT("geo.Views.Channels"),
	TEXT("geo.Views.Channels <quanti> <campo totale> <campo verticale> [larghezza=1280] [altezza=720] - canali affiancati (Canale1, Canale2...), ognuno in una finestra."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		if (Args.Num() < 3) { GeoViewsConsole::Report(TEXT("Uso: geo.Views.Channels <quanti> <campo totale> <campo verticale> [larghezza] [altezza]   (es. 3 180 40)"), FColor::Yellow); return; }
		const int32 Made = Subsystem->AddSideBySide(static_cast<int32>(GeoViewsConsole::Number(Args, 0, 3.0)), GeoViewsConsole::Number(Args, 1, 180.0),
			GeoViewsConsole::Number(Args, 2, 40.0), static_cast<int32>(GeoViewsConsole::Number(Args, 3, 1280.0)),
			static_cast<int32>(GeoViewsConsole::Number(Args, 4, 720.0)));
		GeoViewsConsole::Report(FString::Printf(TEXT("%d canali affiancati. geo.Views.Window CanaleN <x> <y> <larghezza> <altezza> 1 per metterli sui monitor."), Made));
		GeoViewsConsole::Report(TEXT("  Ogni canale ridisegna la scena intera: con tre canali il frame costa circa tre volte."), FColor::White);
	}));

// --- geo.Views.Mirror ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsMirrorCommand(
	TEXT("geo.Views.Mirror"),
	TEXT("geo.Views.Mirror [campo=40] [larghezza=800] [altezza=200] - lo specchietto retrovisore: guarda dietro, immagine girata."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		const GeoViewChannels::FChannel Mirror = GeoViewChannels::RearMirror(FMath::Clamp(GeoViewsConsole::Number(Args, 0, 40.0), 5.0, 170.0),
			static_cast<int32>(GeoViewsConsole::Number(Args, 1, 800.0)), static_cast<int32>(GeoViewsConsole::Number(Args, 2, 200.0)));
		const bool bDone = Subsystem->AddView(TEXT("Specchietto"), Mirror, EGeoViewMount::Occhio, true);
		GeoViewsConsole::ReportResult(bDone, TEXT("Specchietto aperto."), TEXT("Specchietto"));
	}));

// --- geo.Views.Window ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsWindowCommand(
	TEXT("geo.Views.Window"),
	TEXT("geo.Views.Window <nome> [x y larghezza altezza] [senza bordi 0|1] - apre (o riapre) e mette la finestra di una vista; senza bordi per un proiettore."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		if (Args.Num() < 1) { GeoViewsConsole::Report(TEXT("Uso: geo.Views.Window <nome> [x y larghezza altezza] [senza bordi]"), FColor::Yellow); return; }
		const bool bDone = Subsystem->SetViewWindow(FName(*Args[0]), static_cast<int32>(GeoViewsConsole::Number(Args, 1, 100.0)),
			static_cast<int32>(GeoViewsConsole::Number(Args, 2, 100.0)), static_cast<int32>(GeoViewsConsole::Number(Args, 3, 0.0)),
			static_cast<int32>(GeoViewsConsole::Number(Args, 4, 0.0)), GeoViewsConsole::Number(Args, 5, 0.0) != 0.0);
		GeoViewsConsole::ReportResult(bDone, FString::Printf(TEXT("Finestra di '%s' aperta."), *Args[0]), Args[0]);
	}));

// --- geo.Views.Pose -----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsPoseCommand(
	TEXT("geo.Views.Pose"),
	TEXT("geo.Views.Pose <nome> <lat> <lon> <quota m> [rotta] [beccheggio] [rollio] - la vista smette di seguire la camera e guarda da un punto fisso."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		if (Args.Num() < 4) { GeoViewsConsole::Report(TEXT("Uso: geo.Views.Pose <nome> <lat> <lon> <quota m> [rotta] [beccheggio] [rollio]"), FColor::Yellow); return; }
		const bool bDone = Subsystem->SetViewGeoPose(FName(*Args[0]), GeoViewsConsole::Number(Args, 1, 0.0), GeoViewsConsole::Number(Args, 2, 0.0),
			GeoViewsConsole::Number(Args, 3, 0.0), GeoViewsConsole::Number(Args, 4, 0.0), GeoViewsConsole::Number(Args, 5, 0.0), GeoViewsConsole::Number(Args, 6, 0.0));
		GeoViewsConsole::ReportResult(bDone, FString::Printf(TEXT("'%s' guarda da un punto fisso (geo.Views.Eye %s per tornare alla camera)."), *Args[0], *Args[0]), Args[0]);
	}));

// --- geo.Views.Eye ------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsEyeCommand(
	TEXT("geo.Views.Eye"),
	TEXT("geo.Views.Eye <nome> - la vista torna a seguire la camera."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem || Args.Num() < 1) { return; }
		GeoViewsConsole::ReportResult(Subsystem->SetViewEye(FName(*Args[0])), FString::Printf(TEXT("'%s' segue la camera."), *Args[0]), Args[0]);
	}));

// --- geo.Views.Remove ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsRemoveCommand(
	TEXT("geo.Views.Remove"),
	TEXT("geo.Views.Remove <nome|tutte> - toglie una vista (o tutte), con la sua finestra."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem || Args.Num() < 1) { return; }
		if (Args[0].Equals(TEXT("tutte"), ESearchCase::IgnoreCase) || Args[0].Equals(TEXT("all"), ESearchCase::IgnoreCase))
		{
			GeoViewsConsole::Report(FString::Printf(TEXT("%d viste tolte."), Subsystem->RemoveViews(nullptr)));
			return;
		}
		GeoViewsConsole::ReportResult(Subsystem->RemoveView(FName(*Args[0])), FString::Printf(TEXT("'%s' tolta."), *Args[0]), Args[0]);
	}));

// --- geo.Views.Lod ------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsLodCommand(
	TEXT("geo.Views.Lod"),
	TEXT("geo.Views.Lod <0|1> [nome] - le viste in piu' (o una sola) entrano nella scelta delle tile del terreno."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		const bool bValue = Args.Num() >= 1 ? FCString::Atoi(*Args[0]) != 0 : !Subsystem->IsLodEnabled();
		if (Args.Num() >= 2)
		{
			GeoViewsConsole::ReportResult(Subsystem->SetViewAffectsLod(FName(*Args[1]), bValue),
				FString::Printf(TEXT("'%s' %s nella scelta delle tile."), *Args[1], bValue ? TEXT("entra") : TEXT("non entra")), Args[1]);
			return;
		}
		Subsystem->SetLodEnabled(bValue);
		GeoViewsConsole::Report(bValue ? FString(TEXT("Il terreno guarda tutte le viste.")) : FString(TEXT("Il terreno guarda solo la vista principale: i canali laterali avranno tile grossolane.")));
	}));

// --- geo.Views.Exposure -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoViewsExposureCommand(
	TEXT("geo.Views.Exposure"),
	TEXT("geo.Views.Exposure <EV100|auto> - un'esposizione fissa per tutte le viste (i canali affiancati non saltano di luce ai bordi), o automatica."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoViewsSubsystem* Subsystem = GeoViewsConsole::Get(World);
		if (!Subsystem) { return; }
		if (Args.Num() < 1 || Args[0].Equals(TEXT("auto"), ESearchCase::IgnoreCase))
		{
			Subsystem->SetExposure(true, Subsystem->GetExposureEv100());
			GeoViewsConsole::Report(TEXT("Esposizione automatica, vista per vista."));
			return;
		}
		Subsystem->SetExposure(false, FCString::Atod(*Args[0]));
		GeoViewsConsole::Report(FString::Printf(TEXT("Esposizione fissa per tutte le viste: EV100 %.1f (giorno pieno ~14, nuvoloso ~12, crepuscolo ~6)."), Subsystem->GetExposureEv100()));
	}));
