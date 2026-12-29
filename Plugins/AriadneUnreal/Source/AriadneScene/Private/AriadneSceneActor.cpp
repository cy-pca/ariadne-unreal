#include "AriadneSceneActor.h"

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
#include "DynamicMesh/DynamicMesh3.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/Paths.h"
#include "ShaderCompiler.h"
#include "UnrealClient.h"

namespace
{
// The document's light intensities are about 1 for a sun over surfaces in display colours. Pi of
// them lights a white surface facing the sun to 1, which the camera's fixed exposure shows as is.
constexpr float SunScale = UE_PI;
// The sky the atmosphere makes under that sun lights a surface a tenth or so as much as the sun
// does; what the rig adds round its sun (ambient, environment, fill) sets how much of it is wanted.
constexpr float SkyScale = 2.0f;
// Rendered frames a shot waits for with the document held still: the sky's capture and the
// temporal upscaler both build their picture over many.
constexpr int32 SettleFrames = 120;
// The longest frame the document is told of: past it (a hitch, a load) time is let go.
constexpr double LongestFrame = 0.25;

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
	SkyLight->bLowerHemisphereIsBlack = false;
	SkyLight->SetVisibility(false);

	Lines = CreateDefaultSubobject<ULineBatchComponent>(TEXT("Lines"));
	Lines->SetupAttachment(RootComponent);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(RootComponent);
	Camera->bOverrideAspectRatioAxisConstraint = true;
	Camera->SetAspectRatioAxisConstraint(AspectRatio_MaintainXFOV);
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
	if (Runtime->Shim().tick(Runtime->Get(), FMath::Clamp<double>(DeltaSeconds, 0.0, LongestFrame)) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne: %s; the document is closed"), *Runtime->LastError());
		Close();
		return;
	}
	Drain();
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
	float Around = FMath::Max(0.0f, Stage.ambient);
	int32 Others = 0;
	for (int32 I = 0; I < Stage.light_count; ++I)
	{
		const cvc_ue_light& Light = Stage.lights[I];
		if (Light.role == CVC_UE_LIGHT_ROLE_ENVIRONMENT)
		{
			Around += Light.intensity;
		}
		else if (Light.role == CVC_UE_LIGHT_ROLE_FILL || Light.role == CVC_UE_LIGHT_ROLE_WASH)
		{
			Around += 0.5f * Light.intensity; // from one side: about half of it reaches a surface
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
	Sun->SetVisibility(Key != nullptr);
	Sky->SetVisibility(Key != nullptr);
	SkyLight->SetVisibility(Key != nullptr);
	if (Key)
	{
		Sun->SetWorldRotation(Ariadne::Direction(Key->direction).Rotation());
		Sun->SetLightColor(Ariadne::Linear(Key->color), false);
		Sun->SetIntensity(SunScale * Key->intensity);
		Sun->SetCastShadows(Stage.shadows && Key->casts_shadow);
		SkyLight->SetIntensity(SkyScale * Around);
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
		if (UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Component))
		{
			Primitive->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Primitive->SetGenerateOverlapEvents(false);
			Primitive->SetCanEverAffectNavigation(false);
		}
		if (UDynamicMeshComponent* Mesh = Cast<UDynamicMeshComponent>(Component))
		{
			Mesh->SetTangentsType(EDynamicMeshComponentTangentsMode::NoTangents);
			Mesh->SetMeshDrawPath(EDynamicMeshDrawPath::StaticDraw);
		}
		if (UInstancedStaticMeshComponent* Instanced = Cast<UInstancedStaticMeshComponent>(Component))
		{
			Instanced->SetNumCustomDataFloats(3);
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
		(Node->bHasVertexColors || Node->bHasInstanceColors) != bHadColors)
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
		// Phong's ambient and diffuse are both how much of its colour a surface gives back; its
		// highlight's power n is a Blinn-Phong lobe as wide as GGX at alpha = sqrt(2 / (n + 2)).
		const float Albedo = From.pbr ? 1.0f : FMath::Clamp(From.ambient + From.diffuse, 0.0f, 1.0f);
		const float Alpha = FMath::Sqrt(2.0f / (FMath::Max(From.specular_power, 0.0f) + 2.0f));
		To->SetVectorParameterValue(TEXT("Color"), Ariadne::Linear(From.color));
		To->SetScalarParameterValue(TEXT("Albedo"), Albedo);
		To->SetScalarParameterValue(TEXT("UseVertexColor"), From.vertex_colors && Node.bHasVertexColors ? 1.0f : 0.0f);
		To->SetScalarParameterValue(TEXT("UseInstanceColor"), Node.bHasInstanceColors ? 1.0f : 0.0f);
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
		Primitive->SetMaterial(0, To);
	}
	Primitive->SetCastShadow(From.casts_shadow && From.lit && !bTranslucent);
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

void AAriadneSceneActor::ApplyInstances(FAriadneSceneNode& Node, const cvc_ue_instances& From)
{
	UInstancedStaticMeshComponent* To = CastChecked<UInstancedStaticMeshComponent>(Node.Component);
	if (From.look)
	{
		const cvc_ue_look& Look = *From.look;
		UStaticMesh* Mesh = nullptr;
		Node.LookOffset = FTransform::Identity;
		if (Look.kind == CVC_UE_LOOK_MESH && Look.mesh)
		{
			Mesh = Ariadne::ToStaticMesh(this, *Look.mesh, OpaqueMaterial);
			Node.bHasVertexColors = Look.mesh->colors != nullptr;
			Node.Texture = Ariadne::ToTexture(this, Look.mesh->texture);
			Node.TextureKey = Look.mesh->texture.key;
		}
		else if (Look.kind == CVC_UE_LOOK_VEHICLE)
		{
			// A box the vehicle's size, from the ground its wheels stand on (its model comes later).
			const cvc_ue_vehicle_size& Size = Look.size;
			const double Height = Size.wheel_radius + Size.height;
			Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")); // a 1 m cube
			Node.LookOffset = FTransform(FQuat::Identity,
				FVector(0.0, 0.0, Size.base_z + 0.5 * Height) * Ariadne::UnitsPerMetre,
				FVector(Size.length, Size.width, Height));
		}
		To->SetStaticMesh(Mesh);
	}

	const int32 Count = int32(From.count);
	TArray<FTransform>& Poses = Node.Poses;
	Poses.SetNum(Count, EAllowShrinking::No);
	for (int32 I = 0; I < Count; ++I)
	{
		Poses[I] = Node.LookOffset * Ariadne::Transform(From.poses + 16 * I);
		if (From.hidden && From.hidden[I])
		{
			Poses[I].SetScale3D(FVector::ZeroVector);
		}
	}
	const bool bRecounted = To->GetInstanceCount() != Count;
	if (bRecounted)
	{
		To->ClearInstances();
		To->AddInstances(Poses, false);
	}
	else if (Count > 0)
	{
		To->BatchUpdateInstancesTransforms(0, Poses, false, true, false);
	}
	Node.bHasInstanceColors = From.colors != nullptr;
	if (From.colors && Count > 0)
	{
		To->SetCustomData(0, Count - 1, TConstArrayView<float>(From.colors, 3 * Count), true);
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
		Node.LineColors.Add(Ariadne::Linear(From.colors ? From.colors + 3 * P : Material.color));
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
