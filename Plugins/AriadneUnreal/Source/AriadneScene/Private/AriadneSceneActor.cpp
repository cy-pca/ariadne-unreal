#include "AriadneSceneActor.h"

#include "Algo/Sort.h"
#include "AriadneConvert.h"
#include "AriadneCoreModule.h"
#include "AriadneRuntime.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/LineBatchComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicRHI.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/Paths.h"
#include "ShaderCompiler.h"
#include "UnrealClient.h"

namespace
{
// A document's lights are display values: libcvc's renderer adds a surface's ambient and sunlit parts
// as they are shown, about 1 in all, and Unreal adds light. This is the light that shows as `Shown`
// on a white surface, under the camera's fixed exposure.
float LightShownAs(float Shown)
{
	return FMath::Pow(FMath::Max(Shown, 0.0f), 2.2f);
}
// What the atmosphere's sky gives level ground, for each unit of light its sun does (measured, with
// the sun 58 degrees up).
const FLinearColor SkyPerSun(0.018f, 0.042f, 0.091f);

TAutoConsoleVariable<float> CVarSun(TEXT("ariadne.sun"), 1.0f,
	TEXT("Scales the light of a document's sun (as the document's stage is next read)."));
TAutoConsoleVariable<float> CVarSky(TEXT("ariadne.sky"), 1.0f,
	TEXT("Scales the light of the sky round a document's sun (as the document's stage is next read)."));
TAutoConsoleVariable<int32> CVarBackground(TEXT("ariadne.background"), 1,
	TEXT("What is behind a document's scene: 1, the colours the document gives; 0, the sky ")
	TEXT("atmosphere (nothing, below the horizon)."));

// Rendered frames a shot waits for with the document held still: the sky's capture and the
// temporal upscaler both build their picture over many.
constexpr int32 SettleFrames = 120;
// The longest frame the document is told of: past it (a hitch, a load) time is let go.
constexpr double LongestFrame = 0.25;
// A vehicle model with paint of its own is drawn in it up to here, and from twice as far in its
// instance's colour, which tells a convoy from another (cm).
constexpr float PaintFades = 6000.0f;

UMaterialInterface* LoadMaterial(const TCHAR* Name)
{
	const FString Path = FString::Printf(TEXT("/AriadneUnreal/Materials/%s.%s"), Name, Name);
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, *Path);
	if (!Material)
	{
		UE_LOG(LogAriadne, Error,
			TEXT("%s is missing: the scene is drawn in the engine's default material"), *Path);
	}
	return Material;
}

UPrimitiveComponent* SetUpPrimitive(USceneComponent* Component)
{
	UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Component);
	if (Primitive)
	{
		Primitive->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Primitive->SetGenerateOverlapEvents(false);
		Primitive->SetCanEverAffectNavigation(false);
		// Otherwise nothing beyond the sun's shadow distance (400 m) casts one, and a document's
		// camera may look at all of its city from further away.
		Primitive->bCastFarShadow = true;
	}
	if (UInstancedStaticMeshComponent* Instanced = Cast<UInstancedStaticMeshComponent>(Component))
	{
		Instanced->SetNumCustomDataFloats(3);
	}
	return Primitive;
}

// Put `To`'s instances at `Poses`, each in its colour (3 display values an instance, or none). They
// are moved where they are, not built again, and the renderer is told where each one was.
void Place(UInstancedStaticMeshComponent* To, const TArray<FTransform>& Poses, TArray<FTransform>& Last,
	TConstArrayView<float> Colors)
{
	const int32 Count = Poses.Num();
	if (To->GetInstanceCount() != Count)
	{
		To->ClearInstances();
		To->AddInstances(Poses, false);
		// Adding them leaves out where each one was: turned on again, that is taken from where it is.
		To->SetHasPerInstancePrevTransforms(false);
		To->SetHasPerInstancePrevTransforms(true);
		Last = Poses;
	}
	if (Count == 0)
	{
		return;
	}
	To->BatchUpdateInstancesTransforms(0, Poses, Last, false, false, false);
	Last = Poses;
	if (Colors.Num() == 3 * Count && FMemory::Memcmp(To->PerInstanceSMCustomData.GetData(), Colors.GetData(),
										 Colors.Num() * sizeof(float)) != 0)
	{
		To->SetCustomData(0, Count - 1, Colors, false);
	}
}

cvc_ue_visitor MakeVisitor(AAriadneSceneActor* Actor)
{
	cvc_ue_visitor V{};
	V.struct_size = sizeof(V);
	V.user = Actor;
	V.stage = [](void* User, const cvc_ue_stage* Stage) {
		static_cast<AAriadneSceneActor*>(User)->ApplyStage(*Stage);
	};
	V.removed = [](void* User, uint64_t Id, const char*) {
		static_cast<AAriadneSceneActor*>(User)->ApplyRemoved(Id);
	};
	V.changed = [](void* User, const cvc_ue_node* Node, uint32_t What) {
		static_cast<AAriadneSceneActor*>(User)->ApplyChanged(*Node, What);
	};
	V.camera = [](void* User, const cvc_ue_camera* View) {
		static_cast<AAriadneSceneActor*>(User)->ApplyCamera(*View);
	};
	return V;
}
} // namespace

AAriadneSceneActor::AAriadneSceneActor()
{
	PrimaryActorTick.bCanEverTick = true;

	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("Scene"));
	SceneRoot->SetupAttachment(RootComponent);

	Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Sun"));
	Sun->SetupAttachment(RootComponent);
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->bAtmosphereSunLight = true;
	Sun->SetVisibility(false);

	Sky = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("Sky"));
	Sky->SetupAttachment(RootComponent);
	Sky->SetVisibility(false);

	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(RootComponent);
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->bRealTimeCapture = true;
	SkyLight->bLowerHemisphereIsBlack = true; // a colour: ApplyStage's
	SkyLight->SetVisibility(false);

	Lines = CreateDefaultSubobject<ULineBatchComponent>(TEXT("Lines"));
	Lines->SetupAttachment(RootComponent);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(RootComponent);
	Camera->bOverrideAspectRatioAxisConstraint = true;
	Camera->SetAspectRatioAxisConstraint(AspectRatio_MaintainXFOV);

	// The document's background, behind everything and round the camera wherever it goes. It is not
	// part of the sky the sky light sees.
	Background = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Background"));
	Background->SetupAttachment(Camera);
	Background->SetUsingAbsoluteRotation(true);
	Background->SetRelativeScale3D(FVector(2.0e5)); // a 1 m sphere: 100 km off
	Background->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Background->SetCastShadow(false);
	Background->bVisibleInRealTimeSkyCaptures = false;
	Background->SetVisibility(false);

	// The document's lights are fixed, so the exposure is too: a picture's brightness is the
	// scene's, not what the camera last looked at.
	FPostProcessSettings& Look = Camera->PostProcessSettings;
	Look.bOverride_AutoExposureMethod = true;
	Look.AutoExposureMethod = AEM_Manual;
	Look.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Look.AutoExposureApplyPhysicalCameraExposure = false;
	Look.bOverride_AutoExposureBias = true;
	Look.AutoExposureBias = 0.0f;
	Look.bOverride_MotionBlurAmount = true;
	Look.MotionBlurAmount = 0.0f;
	Look.bOverride_VignetteIntensity = true;
	Look.VignetteIntensity = 0.0f;
	Look.bOverride_BloomIntensity = true;
	Look.BloomIntensity = 0.0f;
	Look.bOverride_LensFlareIntensity = true;
	Look.LensFlareIntensity = 0.0f;
}

AAriadneSceneActor::AAriadneSceneActor(FVTableHelper& Helper) : Super(Helper) {}

AAriadneSceneActor::~AAriadneSceneActor() = default;

AAriadneSceneActor* AAriadneSceneActor::Find(UWorld* World, bool bSpawn)
{
	if (!World)
	{
		return nullptr;
	}
	for (TActorIterator<AAriadneSceneActor> It(World); It; ++It)
	{
		return *It;
	}
	return bSpawn ? World->SpawnActor<AAriadneSceneActor>() : nullptr;
}

bool AAriadneSceneActor::Open(const FString& Document, const TArray<FString>& Args)
{
	Close();
	if (!OpaqueMaterial)
	{
		OpaqueMaterial = LoadMaterial(TEXT("M_Ariadne"));
		TranslucentMaterial = LoadMaterial(TEXT("MI_AriadneTranslucent"));
		UnlitMaterial = LoadMaterial(TEXT("MI_AriadneUnlit"));
		BackgroundMaterial = LoadMaterial(TEXT("M_AriadneBackground"));
		Background->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")));
	}
	FString Error;
	Runtime = FAriadneRuntime::Open(Document, Args, FAriadneRuntime::NetAllow(), Error);
	if (!Runtime)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.open: %s"), *Error);
		return false;
	}
	UE_LOG(LogAriadne, Display, TEXT("ariadne.open: %s"), *Document);
	bViewTaken = false;
	Aspect = 0.0;
	UpdateAspect();
	Drain();
	return true;
}

void AAriadneSceneActor::Close()
{
	Runtime.Reset();
	Shot = EShotPhase::None;
	for (TPair<uint64, FAriadneSceneNode>& Node : Nodes)
	{
		if (Node.Value.Component)
		{
			Node.Value.Component->DestroyComponent();
		}
	}
	Nodes.Reset();
	ShowTags.Reset();
	HideTags.Reset();
	Lines->Flush();
	Sun->SetVisibility(false);
	Sky->SetVisibility(false);
	SkyLight->SetVisibility(false);
	Background->SetVisibility(false);
}

void AAriadneSceneActor::EndPlay(const EEndPlayReason::Type Reason)
{
	Close();
	Super::EndPlay(Reason);
}

void AAriadneSceneActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Runtime)
	{
		return;
	}
	if (!bViewTaken)
	{
		if (APlayerController* Player = GetWorld()->GetFirstPlayerController())
		{
			Player->SetViewTarget(this);
			bViewTaken = true;
		}
	}
	UpdateAspect();
	if (AdvanceShot())
	{
		return;
	}
	const double Began = FPlatformTime::Seconds();
	if (Runtime->Shim().tick(Runtime->Get(), FMath::Clamp<double>(DeltaSeconds, 0.0, LongestFrame)) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne: %s; the document is closed"), *Runtime->LastError());
		Close();
		return;
	}
	Drain();
	AdvanceMeasure(FPlatformTime::Seconds() - Began);
}

void AAriadneSceneActor::SetState(const FString& Key, const FString& Value)
{
	if (!Runtime || Runtime->Shim().state_set(Runtime->Get(), TCHAR_TO_UTF8(*Key), TCHAR_TO_UTF8(*Value)) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.set: %s"),
			Runtime ? *Runtime->LastError() : TEXT("no document is open"));
	}
}

void AAriadneSceneActor::Drain()
{
	const cvc_ue_visitor Visitor = MakeVisitor(this);
	if (Runtime->Shim().drain(Runtime->Get(), &Visitor) < 0)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne: %s"), *Runtime->LastError());
	}
	if (bVisibilityChanged)
	{
		UpdateVisibility();
	}
	if (bLinesChanged)
	{
		UpdateLines();
	}
	SettleInstances();
}

// ---- the frame rate ------------------------------------------------------------------------------

void AAriadneSceneActor::Measure(float Seconds, bool bQuit)
{
	if (!Runtime)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.measure: no document is open"));
		return;
	}
	const float Timeout = FAriadneRuntime::FetchTimeout();
	if (Timeout > 0.0f && Runtime->Shim().fetch_data(Runtime->Get(), Timeout) < 0)
	{
		UE_LOG(LogAriadne, Warning, TEXT("ariadne.measure: %s"), *Runtime->LastError());
	}
	constexpr double WarmUp = 10.0;
	MeasureFrom = FPlatformTime::Seconds() + WarmUp;
	MeasureTo = MeasureFrom + FMath::Max(1.0f, Seconds);
	MeasureLast = 0.0;
	bMeasureQuits = bQuit;
	FrameTimes.Reset();
	GpuTimes.Reset();
	DocumentTimes.Reset();
	RollOff.Reset();
	SteerOff.Reset();
	WheelsBefore.Reset();
}

// Each wheel as its component has it, from the last frame to this one: a wheel that rolls turns
// about its axle, its top going the way its hub goes, by how far that is over its radius, and its
// axle is square to that way.
void AAriadneSceneActor::MeasureWheels()
{
	for (const TPair<uint64, FAriadneSceneNode>& Pair : Nodes)
	{
		const UInstancedStaticMeshComponent* Wheels = Pair.Value.Wheels;
		const UStaticMesh* Mesh = Wheels ? Wheels->GetStaticMesh() : nullptr;
		if (!Mesh)
		{
			continue;
		}
		const double Radius = Mesh->GetBoundingBox().GetExtent().Z;
		const int32 Count = Wheels->GetInstanceCount();
		TArray<FTransform>& Before = WheelsBefore.FindOrAdd(Pair.Key);
		const bool bFirst = Before.Num() != Count;
		Before.SetNum(Count);
		for (int32 I = 0; I < Count; ++I)
		{
			FTransform Now;
			Wheels->GetInstanceTransform(I, Now, true);
			const FTransform Was = Before[I];
			Before[I] = Now;
			const FVector Way = Now.GetLocation() - Was.GetLocation();
			const double Far = Way.Size();
			if (bFirst || Far < 5.0 || Far > 500.0)
			{
				continue; // it stands, or was put there
			}
			const FVector Axle = (Was.GetUnitAxis(EAxis::Y) + Now.GetUnitAxis(EAxis::Y)).GetSafeNormal();
			const FVector Ahead = (Axle ^ FVector::UpVector).GetSafeNormal(); // a turn about Axle takes up to here
			const FQuat Turn = Now.GetRotation() * Was.GetRotation().Inverse();
			const double Turned = 2.0 * FMath::Atan2(FVector(Turn.X, Turn.Y, Turn.Z) | Was.GetUnitAxis(EAxis::Y), Turn.W);
			const double Along = Way | Ahead;
			RollOff.Add(float(FMath::Abs(FMath::UnwindRadians(Turned - Along / Radius)) * Radius / Far));
			SteerOff.Add(float(FMath::Acos(FMath::Min(1.0, FMath::Abs(Along) / Way.Size2D()))));
		}
	}
}

void AAriadneSceneActor::AdvanceMeasure(double DocumentSeconds)
{
	const double Now = FPlatformTime::Seconds();
	if (MeasureTo <= 0.0 || Now < MeasureFrom)
	{
		return;
	}
	if (MeasureLast > 0.0)
	{
		FrameTimes.Add(float(1000.0 * (Now - MeasureLast)));
		GpuTimes.Add(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
		DocumentTimes.Add(float(1000.0 * DocumentSeconds));
	}
	MeasureWheels();
	MeasureLast = Now;
	if (Now < MeasureTo)
	{
		return;
	}
	MeasureTo = 0.0;
	const auto Say = [](TArray<float>& Times) {
		Algo::Sort(Times);
		const int32 Last = Times.Num() - 1;
		return Last < 0 ? FString(TEXT("-"))
						: FString::Printf(TEXT("%.2f / %.2f / %.2f"), Times[Last / 2], Times[int32(0.95f * Last)], Times[Last]);
	};
	double Total = 0.0;
	for (const float Time : FrameTimes)
	{
		Total += Time;
	}
	const int32 Frames = FrameTimes.Num();
	UE_LOG(LogAriadne, Display,
		TEXT("ariadne.measure: %.1f frames a second (%d frames); ms, median / 95%% / most: frame %s, GPU %s, document %s"),
		Total > 0.0 ? 1000.0 * Frames / Total : 0.0, Frames, *Say(FrameTimes), *Say(GpuTimes), *Say(DocumentTimes));
	if (!RollOff.IsEmpty())
	{
		const int32 Steps = RollOff.Num();
		Algo::Sort(RollOff);
		Algo::Sort(SteerOff);
		UE_LOG(LogAriadne, Display,
			TEXT("ariadne.measure: wheels as drawn, %d steps, median / 90%%: roll %.4f / %.4f m a metre off, steer %.4f / %.4f rad off"),
			Steps, RollOff[Steps / 2], RollOff[int32(0.9 * Steps)], SteerOff[Steps / 2], SteerOff[int32(0.9 * Steps)]);
	}
	WheelsBefore.Reset();
	if (bMeasureQuits)
	{
		FPlatformMisc::RequestExitWithStatus(false, 0);
	}
}

// ---- shots ---------------------------------------------------------------------------------------

void AAriadneSceneActor::TakeShot(const FString& File, int32 Frames, bool bQuit)
{
	if (!Runtime)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.shot: no document is open"));
		return;
	}
	const float Timeout = FAriadneRuntime::FetchTimeout();
	if (Timeout > 0.0f && Runtime->Shim().fetch_data(Runtime->Get(), Timeout) < 0)
	{
		UE_LOG(LogAriadne, Warning, TEXT("ariadne.shot: %s"), *Runtime->LastError());
	}
	if (Runtime->Shim().step(Runtime->Get(), uint32(Frames)) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.shot: %s"), *Runtime->LastError());
		return;
	}
	Drain();
	Shot = EShotPhase::Settling;
	ShotFile = File;
	ShotWait = 0;
	bShotQuits = bQuit;
	UE_LOG(LogAriadne, Display, TEXT("ariadne.shot: %d frames run, %d nodes; drawing"), Frames, Nodes.Num());
}

// One frame of a shot; true while it holds the document still.
bool AAriadneSceneActor::AdvanceShot()
{
	if (Shot == EShotPhase::None)
	{
		return false;
	}
	++ShotWait;
	if (Shot == EShotPhase::Settling)
	{
		// Frames in which no time passes: what was still loading (a generated world's models) comes in.
		Runtime->Shim().tick(Runtime->Get(), 0.0);
		Drain();
#if WITH_EDITOR
		if (GShaderCompilingManager && GShaderCompilingManager->IsCompiling())
		{
			ShotWait = 0;
		}
#endif
		if (ShotWait >= SettleFrames)
		{
			IFileManager::Get().Delete(*ShotFile, false, false, true);
			FScreenshotRequest::RequestScreenshot(ShotFile, false, false);
			Shot = EShotPhase::Saving;
			ShotWait = 0;
		}
		return true;
	}
	const bool bSaved = IFileManager::Get().FileExists(*ShotFile);
	if (!bSaved && ShotWait < 600)
	{
		return true;
	}
	if (bSaved)
	{
		UE_LOG(LogAriadne, Display, TEXT("ariadne.shot: saved %s"), *ShotFile);
	}
	else
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.shot: %s was not written"), *ShotFile);
	}
	Shot = EShotPhase::None;
	if (bShotQuits)
	{
		FPlatformMisc::RequestExitWithStatus(false, bSaved ? 0 : 1);
	}
	return true;
}

// ---- the stage and the camera --------------------------------------------------------------------

void AAriadneSceneActor::ApplyStage(const cvc_ue_stage& Stage)
{
	// The sun is the rig's key, or the document's first directional light.
	const cvc_ue_light* Key = nullptr;
	// Everything else is the sky's: what lights level ground, and at most a wall. The rig's ambient
	// is not in it: libcvc's renderer keeps that number and lights nothing with it.
	float Above = 0.0f;
	float Beside = 0.0f;
	int32 Others = 0;
	for (int32 I = 0; I < Stage.light_count; ++I)
	{
		const cvc_ue_light& Light = Stage.lights[I];
		if (Light.role == CVC_UE_LIGHT_ROLE_ENVIRONMENT || Light.role == CVC_UE_LIGHT_ROLE_FILL ||
			Light.role == CVC_UE_LIGHT_ROLE_WASH)
		{
			Above += Light.intensity * FMath::Max(0.0f, -Light.direction[2]);
			Beside += Light.intensity * FMath::Sqrt(FMath::Square(Light.direction[0]) + FMath::Square(Light.direction[1]));
		}
		else if (!Key && Light.kind == CVC_UE_LIGHT_DIRECTIONAL)
		{
			Key = &Light;
		}
		else
		{
			++Others;
		}
	}
	if (Others > 0)
	{
		UE_LOG(LogAriadne, Warning,
			TEXT("ariadne: %d of the document's %d lights are not its sun or its fill and are not drawn"),
			Others, Stage.light_count);
	}
	InShade = InSun = Above;
	Sun->SetVisibility(Key != nullptr);
	Sky->SetVisibility(Key != nullptr);
	SkyLight->SetVisibility(Key != nullptr);
	if (Key)
	{
		const FVector Direction = Ariadne::Direction(Key->direction);
		Sun->SetWorldRotation(Direction.Rotation());
		Sun->SetCastShadows(Stage.shadows && Key->casts_shadow);
		// Level ground is as bright as the document has it, in the shade and in the sun (SetLevels):
		// the sky's part, and the sun's the rest. In the sun it gets a light of 1 at most, so that a
		// surface that gives all of it back is white and no more, as libcvc's renderer clips it.
		const float Slope = FMath::Max(0.1f, float(-Direction.Z));
		InSun = InShade + Key->intensity * Slope;
		const float Full = FMath::Max(1.0f, LightShownAs(InSun));
		const float SkyLit = LightShownAs(InShade) / Full;
		const float SunLit = (LightShownAs(InSun) / Full - SkyLit) / Slope;
		const float SunLux = UE_PI * CVarSun.GetValueOnGameThread() * SunLit;
		// The light is the document's as it reaches the ground, not before its way through the air.
		const FLinearColor Air = Sky->GetAtmosphereTransmitanceOnGroundAtPlanetTop(Sun);
		FLinearColor Color = Ariadne::Linear(Key->color);
		Color = FLinearColor(Color.R / FMath::Max(Air.R, 0.05f), Color.G / FMath::Max(Air.G, 0.05f),
			Color.B / FMath::Max(Air.B, 0.05f));
		const float Most = FMath::Max(Color.GetMax(), UE_SMALL_NUMBER);
		Sun->SetLightColor(Color / Most);
		Sun->SetIntensity(SunLux * Most);
		// The document's sky is white: the atmosphere's blue is taken out of its light (not out of the
		// sky itself).
		const FLinearColor FromSky = SkyPerSun * FMath::Max(SunLux / UE_PI, UE_SMALL_NUMBER);
		const FLinearColor White(FromSky.R / FromSky.R, FromSky.R / FromSky.G, FromSky.R / FromSky.B);
		const float SkyScale = CVarSky.GetValueOnGameThread() * SkyLit / FromSky.R;
		SkyLight->SetLightColor(White);
		SkyLight->SetIntensity(SkyScale);
		// A wall sees half the sky and half of what is below the horizon, where the atmosphere is
		// black: that gives the wall what the sky leaves it short of.
		const float Below = FMath::Max(0.0f, 2.0f * LightShownAs(Beside) / Full - SkyLit) / FMath::Max(SkyLit, UE_SMALL_NUMBER);
		SkyLight->SetLowerHemisphereColor((FromSky * Below).CopyWithNewOpacity(1.0f)); // (its cover)
	}
	for (TPair<uint64, FAriadneSceneNode>& Node : Nodes)
	{
		SetLevels(Node.Value);
	}
	const bool bBackground = Stage.has_background && CVarBackground.GetValueOnGameThread() != 0 && BackgroundMaterial;
	Background->SetVisibility(bBackground);
	Sky->SetAerialPespectiveViewDistanceScale(bBackground ? 0.0f : 1.0f); // no air in front of it
	if (bBackground)
	{
		UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Background->GetMaterial(0));
		if (!Material)
		{
			Material = UMaterialInstanceDynamic::Create(BackgroundMaterial, this);
			Background->SetMaterial(0, Material);
		}
		const float *Top = Stage.background_top, *Bottom = Stage.background_bottom;
		Material->SetVectorParameterValue(TEXT("Top"), FLinearColor(Top[0], Top[1], Top[2]));
		Material->SetVectorParameterValue(TEXT("Bottom"), FLinearColor(Bottom[0], Bottom[1], Bottom[2]));
	}

	ShowTags.Reset();
	HideTags.Reset();
	for (int32 I = 0; I < Stage.main_show_count; ++I)
	{
		ShowTags.Add(UTF8_TO_TCHAR(Stage.main_show[I]));
	}
	for (int32 I = 0; I < Stage.main_hide_count; ++I)
	{
		HideTags.Add(UTF8_TO_TCHAR(Stage.main_hide[I]));
	}
	bVisibilityChanged = true;
}

void AAriadneSceneActor::ApplyCamera(const cvc_ue_camera& View)
{
	if (FCStringAnsi::Strcmp(View.viewer, "main") != 0)
	{
		return; // a minimap's
	}
	const FVector Eye = Ariadne::Position(View.eye), Focal = Ariadne::Position(View.focal);
	const FVector Up = Ariadne::Direction(View.up);
	if (!(Focal - Eye).IsNearlyZero())
	{
		Camera->SetWorldLocationAndRotation(Eye, FRotationMatrix::MakeFromXZ(Focal - Eye, Up).ToQuat());
	}
	VerticalFov = View.fov_deg;
	bParallel = View.parallel != 0;
	ParallelScale = View.parallel_scale;
	UpdateCamera();
}

void AAriadneSceneActor::UpdateAspect()
{
	const UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
	FVector2D Size = FVector2D::ZeroVector;
	if (Viewport)
	{
		Viewport->GetViewportSize(Size);
	}
	const double Now = Size.X > 0.0 && Size.Y > 0.0 ? Size.X / Size.Y : 16.0 / 9.0;
	if (Now != Aspect)
	{
		Aspect = Now;
		Runtime->Shim().set_aspect(Runtime->Get(), nullptr, Aspect);
		UpdateCamera();
	}
}

void AAriadneSceneActor::UpdateCamera()
{
	// Unreal's field of view is across the picture, the document's up and down it.
	Camera->SetProjectionMode(bParallel ? ECameraProjectionMode::Orthographic : ECameraProjectionMode::Perspective);
	Camera->SetFieldOfView(FMath::RadiansToDegrees(
		2.0 * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(VerticalFov) / 2.0) * Aspect)));
	Camera->SetOrthoWidth(2.0 * ParallelScale * Aspect * Ariadne::UnitsPerMetre);
}

// ---- the nodes -----------------------------------------------------------------------------------

void AAriadneSceneActor::ApplyRemoved(uint64 Id)
{
	FAriadneSceneNode Node;
	if (Nodes.RemoveAndCopyValue(Id, Node))
	{
		if (Node.Component)
		{
			Node.Component->DestroyComponent();
		}
		if (Node.Wheels)
		{
			Node.Wheels->DestroyComponent();
		}
		bLinesChanged |= Node.Kind == CVC_UE_NODE_LINES;
	}
}

void AAriadneSceneActor::ApplyChanged(const cvc_ue_node& From, uint32 What)
{
	if (What & CVC_UE_DIRTY_ADDED)
	{
		UClass* Class = USceneComponent::StaticClass(); // a group's, and what is drawn elsewhere
		if (From.kind == CVC_UE_NODE_MESH)
		{
			Class = UDynamicMeshComponent::StaticClass();
		}
		else if (From.kind == CVC_UE_NODE_INSTANCES)
		{
			Class = UInstancedStaticMeshComponent::StaticClass();
		}
		const FAriadneSceneNode* Parent = Nodes.Find(From.parent);
		USceneComponent* Component = NewObject<USceneComponent>(this, Class, NAME_None, RF_Transient);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetupAttachment(Parent ? Parent->Component.Get() : SceneRoot.Get());
		SetUpPrimitive(Component);
		if (UDynamicMeshComponent* Mesh = Cast<UDynamicMeshComponent>(Component))
		{
			Mesh->SetTangentsType(EDynamicMeshComponentTangentsMode::NoTangents);
			Mesh->SetMeshDrawPath(EDynamicMeshDrawPath::StaticDraw);
		}
		Component->SetRelativeTransform(Ariadne::Transform(From.local));
		Component->RegisterComponent();
		FAriadneSceneNode Added;
		Added.Component = Component;
		Added.Name = UTF8_TO_TCHAR(From.name);
		Added.Parent = From.parent;
		Added.Kind = From.kind;
		Nodes.Add(From.id, MoveTemp(Added));
	}
	FAriadneSceneNode* Node = Nodes.Find(From.id);
	if (!Node || !Node->Component)
	{
		return;
	}
	if (What & CVC_UE_DIRTY_TRANSFORM)
	{
		Node->Component->SetRelativeTransform(Ariadne::Transform(From.local));
		bLinesChanged = true; // (a line node may be under this one)
	}
	if (What & (CVC_UE_DIRTY_ADDED | CVC_UE_DIRTY_VISIBLE | CVC_UE_DIRTY_TAGS))
	{
		Node->bVisible = From.visible != 0;
		Node->Tags.Reset();
		for (int32 I = 0; I < From.tag_count; ++I)
		{
			Node->Tags.Add(UTF8_TO_TCHAR(From.tags[I]));
		}
		bVisibilityChanged = true;
	}
	const bool bHadColors = Node->bHasVertexColors || Node->bHasInstanceColors;
	const uint64 HadTexture = Node->TextureKey;
	const UInstancedStaticMeshComponent* HadWheels = Node->Wheels;
	if (From.mesh)
	{
		ApplyMesh(*Node, *From.mesh);
	}
	if (From.instances)
	{
		ApplyInstances(*Node, *From.instances);
	}
	if (From.lines)
	{
		ApplyLines(*Node, *From.lines, *From.material);
	}
	// Points are a map's markers (tagged for the minimap): they come with the document's UI.
	if ((What & (CVC_UE_DIRTY_ADDED | CVC_UE_DIRTY_MATERIAL)) || Node->TextureKey != HadTexture ||
		Node->Wheels != HadWheels || (Node->bHasVertexColors || Node->bHasInstanceColors) != bHadColors)
	{
		SetUpMaterial(*Node, *From.material);
	}
}

void AAriadneSceneActor::SetUpMaterial(FAriadneSceneNode& Node, const cvc_ue_material& From)
{
	UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Node.Component);
	if (!Primitive)
	{
		return;
	}
	const bool bTranslucent = From.opacity < 1.0f && !From.opaque;
	UMaterialInterface* Base = !From.lit ? UnlitMaterial.Get()
		: bTranslucent					 ? TranslucentMaterial.Get()
										 : OpaqueMaterial.Get();
	if (Base && (!Node.Material || Node.Material->Parent != Base))
	{
		Node.Material = UMaterialInstanceDynamic::Create(Base, this);
	}
	if (UMaterialInstanceDynamic* To = Node.Material)
	{
		// A Phong highlight's power n is a Blinn-Phong lobe as wide as GGX at alpha = sqrt(2 / (n + 2)).
		const float Alpha = FMath::Sqrt(2.0f / (FMath::Max(From.specular_power, 0.0f) + 2.0f));
		To->SetVectorParameterValue(TEXT("Color"), Ariadne::Linear(From.color));
		To->SetScalarParameterValue(TEXT("UseVertexColor"), (From.vertex_colors || Node.Wheels) && Node.bHasVertexColors ? 1.0f : 0.0f);
		To->SetScalarParameterValue(TEXT("UseInstanceColor"), Node.bHasInstanceColors ? 1.0f : 0.0f);
		To->SetVectorParameterValue(TEXT("Paint"), Node.Paint);
		To->SetScalarParameterValue(TEXT("PaintFades"), Node.Wheels && Node.bOwnPaint ? PaintFades : 0.0f);
		To->SetScalarParameterValue(TEXT("UseTexture"), Node.Texture ? 1.0f : 0.0f);
		if (Node.Texture)
		{
			To->SetTextureParameterValue(TEXT("Texture"), Node.Texture);
		}
		To->SetScalarParameterValue(TEXT("Opacity"), From.opacity);
		To->SetScalarParameterValue(TEXT("Metallic"), From.pbr ? From.metallic : 0.0f);
		To->SetScalarParameterValue(TEXT("Roughness"), From.pbr ? From.roughness : FMath::Sqrt(Alpha));
		To->SetScalarParameterValue(TEXT("Specular"), From.pbr ? 0.5f : FMath::Clamp(From.specular, 0.0f, 1.0f));
		To->SetVectorParameterValue(TEXT("Emissive"), Ariadne::Linear(From.emissive));
		if (From.lit) // (SetLevels gives a Phong surface its own)
		{
			To->SetScalarParameterValue(TEXT("Albedo"), 1.0f);
			To->SetScalarParameterValue(TEXT("EmitColor"), 0.0f);
		}
		Primitive->SetMaterial(0, To);
	}
	Node.bPhong = From.lit && !From.pbr;
	Node.Ambient = From.ambient;
	Node.Diffuse = From.diffuse;
	SetLevels(Node);
	Primitive->SetCastShadow(From.casts_shadow && From.lit && !bTranslucent);
	if (Node.Wheels)
	{
		Node.Wheels->SetMaterial(0, Node.Material);
		Node.Wheels->SetCastShadow(Primitive->CastShadow);
	}
}

void AAriadneSceneActor::SetLevels(FAriadneSceneNode& Node)
{
	if (!Node.Material || !Node.bPhong)
	{
		return; // physically based, or its colour as it is
	}
	// libcvc shows a Phong surface as its colour times ambient + diffuse * light, in display values.
	// Here its colour is split into what it gives back of the light and what it shows without any (its
	// ambient), so that level ground comes out the same both in the shade and in the sun.
	const float Shade = LightShownAs(Node.Ambient + Node.Diffuse * InShade);
	const float Lit = LightShownAs(Node.Ambient + Node.Diffuse * InSun);
	const float Full = FMath::Max(1.0f, LightShownAs(InSun));
	const float SkyLit = LightShownAs(InShade) / Full;
	const float SunLit = LightShownAs(InSun) / Full - SkyLit;
	const bool bLights = SunLit > UE_KINDA_SMALL_NUMBER; // without a sun nothing lights the scene
	const float Albedo = bLights ? FMath::Max((Lit - Shade) / SunLit, UE_KINDA_SMALL_NUMBER) : 1.0f;
	const float Own = FMath::Max(0.0f, Shade - (bLights ? Albedo * SkyLit : 0.0f));
	Node.Material->SetScalarParameterValue(TEXT("Albedo"), Albedo);
	Node.Material->SetScalarParameterValue(TEXT("EmitColor"), Own / Albedo); // (of the colour times Albedo)
}

void AAriadneSceneActor::ApplyMesh(FAriadneSceneNode& Node, const cvc_ue_mesh& From)
{
	if (From.texture.key != Node.TextureKey)
	{
		Node.Texture = Ariadne::ToTexture(this, From.texture);
		Node.TextureKey = From.texture.key;
	}
	if (From.key == Node.MeshKey)
	{
		return; // only its texture is new
	}
	Node.MeshKey = From.key;
	Node.bHasVertexColors = From.colors != nullptr;
	UE::Geometry::FDynamicMesh3 Mesh;
	Ariadne::ToDynamicMesh(From, Mesh);
	CastChecked<UDynamicMeshComponent>(Node.Component)->SetMesh(MoveTemp(Mesh));
}

void AAriadneSceneActor::ApplyLook(FAriadneSceneNode& Node, const cvc_ue_look& Look)
{
	UStaticMesh* Mesh = nullptr;
	UStaticMesh* Wheel = nullptr;
	Node.LookOffset = FTransform::Identity;
	if (Look.kind == CVC_UE_LOOK_MESH && Look.mesh)
	{
		Mesh = Ariadne::ToStaticMesh(this, *Look.mesh, OpaqueMaterial);
		Node.bHasVertexColors = Look.mesh->colors != nullptr;
		Node.Texture = Ariadne::ToTexture(this, Look.mesh->texture);
		Node.TextureKey = Look.mesh->texture.key;
	}
	else if (Look.kind == CVC_UE_LOOK_VEHICLE && Look.chassis_mesh && Look.wheel_mesh)
	{
		Mesh = Ariadne::ToStaticMesh(this, *Look.chassis_mesh, OpaqueMaterial);
		Wheel = Ariadne::ToStaticMesh(this, *Look.wheel_mesh, OpaqueMaterial);
		Node.bHasVertexColors = true;
		Node.Texture = nullptr;
		Node.TextureKey = 0;
		Node.Paint = Ariadne::Linear(Look.paint);
		Node.bOwnPaint = Look.own_paint != 0;
		Node.Hubs.Reset();
		for (uint32 I = 0; I < Look.hub_count; ++I)
		{
			Node.Hubs.Append(Look.hubs + 4 * I, 3);
		}
		// The one wheel there is, on the other side of its vehicle.
		Node.RightWheel = Look.wheel_mirror == 1 ? FTransform(FQuat(FVector::ZAxisVector, UE_DOUBLE_PI))
			: Look.wheel_mirror == 2			 ? FTransform(FQuat::Identity, FVector::ZeroVector, FVector(1.0, -1.0, 1.0))
												 : FTransform::Identity;
	}
	else if (Look.kind == CVC_UE_LOOK_VEHICLE)
	{
		// No model (the network is off, or it is still to come): a box the vehicle's size, from the
		// ground its wheels stand on.
		const cvc_ue_vehicle_size& Size = Look.size;
		const double Height = Size.wheel_radius + Size.height;
		Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")); // a 1 m cube
		Node.bHasVertexColors = false;
		Node.LookOffset = FTransform(FQuat::Identity,
			FVector(0.0, 0.0, Size.base_z + 0.5 * Height) * Ariadne::UnitsPerMetre,
			FVector(Size.length, Size.width, Height));
	}
	CastChecked<UInstancedStaticMeshComponent>(Node.Component)->SetStaticMesh(Mesh);

	if (Wheel && !Node.Wheels)
	{
		Node.Wheels = NewObject<UInstancedStaticMeshComponent>(this, NAME_None, RF_Transient);
		Node.Wheels->SetMobility(EComponentMobility::Movable);
		Node.Wheels->SetupAttachment(Node.Component);
		SetUpPrimitive(Node.Wheels);
		Node.Wheels->RegisterComponent();
		bVisibilityChanged = true;
	}
	else if (!Wheel && Node.Wheels)
	{
		Node.Wheels->DestroyComponent();
		Node.Wheels = nullptr;
	}
	if (Wheel)
	{
		Node.Wheels->SetStaticMesh(Wheel);
	}
}

void AAriadneSceneActor::ApplyInstances(FAriadneSceneNode& Node, const cvc_ue_instances& From)
{
	if (From.look)
	{
		ApplyLook(Node, *From.look);
	}

	Node.bPlaced = true;
	const int32 Count = int32(From.count);
	Node.Poses.SetNum(Count, EAllowShrinking::No);
	for (int32 I = 0; I < Count; ++I)
	{
		Node.Poses[I] = Node.LookOffset * Ariadne::Transform(From.poses + 16 * I);
		if (From.hidden && From.hidden[I])
		{
			Node.Poses[I].SetScale3D(FVector::ZeroVector);
		}
	}
	// A model takes a colour from each instance: its own paint, where the document gives none.
	TArray<float> Painted;
	TConstArrayView<float> Colors(From.colors, From.colors ? 3 * Count : 0);
	if (!From.colors && Node.Wheels)
	{
		const FColor Paint = Node.Paint.ToFColorSRGB();
		for (int32 I = 0; I < Count; ++I)
		{
			Painted.Append({Paint.R / 255.0f, Paint.G / 255.0f, Paint.B / 255.0f});
		}
		Colors = Painted;
	}
	Node.bHasInstanceColors = !Colors.IsEmpty();
	Place(CastChecked<UInstancedStaticMeshComponent>(Node.Component), Node.Poses, Node.LastPoses, Colors);
	if (!Node.Wheels)
	{
		return;
	}

	// Each wheel on its hub, turned about its axle and then steered, in its vehicle's frame. (The
	// mirrored y turns a steering angle over, and leaves one about the axle as it is.)
	const int32 Per = From.wheels ? int32(From.wheels_per) : Node.Hubs.Num() / 3;
	Node.WheelPoses.SetNum(Count * Per, EAllowShrinking::No);
	TArray<float> WheelColors;
	WheelColors.Reserve(3 * Count * Per);
	for (int32 I = 0; I < Count; ++I)
	{
		for (int32 W = 0; W < Per; ++W)
		{
			const double* Wheel = From.wheels ? From.wheels + 6 * (I * Per + W) : Node.Hubs.GetData() + 3 * W;
			FTransform At = Wheel[1] < 0.0 ? Node.RightWheel : FTransform::Identity;
			if (From.wheels)
			{
				At *= FTransform(FQuat(FVector::ZAxisVector, -Wheel[3]) * FQuat(FVector::YAxisVector, Wheel[4]));
			}
			At.AddToTranslation(Ariadne::Position(Wheel));
			Node.WheelPoses[I * Per + W] = At * Node.Poses[I];
			if (!Colors.IsEmpty())
			{
				WheelColors.Append(Colors.GetData() + 3 * I, 3);
			}
		}
	}
	Place(Node.Wheels, Node.WheelPoses, Node.LastWheelPoses, WheelColors);
}

// What was placed in the last frame and not in this one (the document is paused, say) stands still:
// without this the renderer would take it to be moving on as it last did, and smear it.
void AAriadneSceneActor::SettleInstances()
{
	for (TPair<uint64, FAriadneSceneNode>& Pair : Nodes)
	{
		FAriadneSceneNode& Node = Pair.Value;
		if (Node.bMoving && !Node.bPlaced)
		{
			Place(CastChecked<UInstancedStaticMeshComponent>(Node.Component), Node.Poses, Node.LastPoses, {});
			if (Node.Wheels)
			{
				Place(Node.Wheels, Node.WheelPoses, Node.LastWheelPoses, {});
			}
		}
		Node.bMoving = Node.bPlaced;
		Node.bPlaced = false;
	}
}

void AAriadneSceneActor::ApplyLines(FAriadneSceneNode& Node, const cvc_ue_lines& From, const cvc_ue_material& Material)
{
	Node.LinePoints.Reset(2 * From.segment_count);
	Node.LineColors.Reset(2 * From.segment_count);
	for (uint32 I = 0; I < 2 * From.segment_count; ++I)
	{
		const uint32 P = From.segments[I];
		Node.LinePoints.Add(Ariadne::Position(From.points + 3 * P));
		const float* Color = From.colors ? From.colors + 3 * P : Material.color;
#if UE_ENABLE_DEBUG_DRAWING
		// Unreal draws a line batch over the finished picture, whose colours are display ones.
		Node.LineColors.Add(FLinearColor(Color[0], Color[1], Color[2]));
#else
		Node.LineColors.Add(Ariadne::Linear(Color));
#endif
	}
	bLinesChanged = true;
}

bool AAriadneSceneActor::HasShownTags(const FAriadneSceneNode& Node) const
{
	bool bShown = Node.Tags.IsEmpty() || ShowTags.IsEmpty();
	for (const FString& Tag : Node.Tags)
	{
		if (HideTags.Contains(Tag))
		{
			return false;
		}
		bShown |= ShowTags.Contains(Tag);
	}
	return bShown;
}

void AAriadneSceneActor::UpdateVisibility()
{
	bVisibilityChanged = false;
	bLinesChanged = true;
	for (TPair<uint64, FAriadneSceneNode>& Node : Nodes)
	{
		// Shown when it and everything it is under is.
		bool bShown = true;
		for (const FAriadneSceneNode* At = &Node.Value; At && bShown; At = Nodes.Find(At->Parent))
		{
			bShown = At->bVisible && HasShownTags(*At);
		}
		Node.Value.Component->SetVisibility(bShown);
		if (Node.Value.Wheels)
		{
			Node.Value.Wheels->SetVisibility(bShown);
		}
	}
}

void AAriadneSceneActor::UpdateLines()
{
	bLinesChanged = false;
	Lines->Flush();
	TArray<FBatchedLine> Batch;
	for (const TPair<uint64, FAriadneSceneNode>& Pair : Nodes)
	{
		const FAriadneSceneNode& Node = Pair.Value;
		if (Node.Kind != CVC_UE_NODE_LINES || !Node.Component->GetVisibleFlag())
		{
			continue;
		}
		const FTransform& ToWorld = Node.Component->GetComponentTransform();
		for (int32 I = 0; I + 1 < Node.LinePoints.Num(); I += 2)
		{
			Batch.Emplace(ToWorld.TransformPosition(Node.LinePoints[I]),
				ToWorld.TransformPosition(Node.LinePoints[I + 1]), Node.LineColors[I], 0.0f, 0.0f, SDPG_World);
		}
	}
	if (!Batch.IsEmpty())
	{
		Lines->DrawLines(Batch);
	}
}
