#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "AriadneSceneActor.generated.h"

class FAriadneRuntime;
class UCameraComponent;
class UDirectionalLightComponent;
class UInstancedStaticMeshComponent;
class ULineBatchComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USkyAtmosphereComponent;
class USkyLightComponent;
class UStaticMeshComponent;
class UTexture2D;
struct cvc_ue_camera;
struct cvc_ue_instances;
struct cvc_ue_lines;
struct cvc_ue_look;
struct cvc_ue_material;
struct cvc_ue_mesh;
struct cvc_ue_node;
struct cvc_ue_stage;

/** One node of the document's scene, as this actor draws it. */
USTRUCT()
struct FAriadneSceneNode
{
	GENERATED_BODY()

	/** A group's plain scene component, a mesh's dynamic mesh or an instances node's instanced mesh. */
	UPROPERTY()
	TObjectPtr<USceneComponent> Component;

	/** Vehicles that have a model: their wheels, every vehicle's in one. Component has their chassis. */
	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> Wheels;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> Material;

	UPROPERTY()
	TObjectPtr<UTexture2D> Texture;

	FString Name;
	uint64 Parent = 0;
	int32 Kind = 0;
	bool bVisible = true;
	bool bHasVertexColors = false;
	bool bHasInstanceColors = false;
	/** A lit material's ambient and diffuse, unless it is a physically based one. */
	bool bPhong = false;
	float Ambient = 0.0f;
	float Diffuse = 1.0f;
	TArray<FString> Tags;
	/** The buffers its mesh was built from (cvc_ue_mesh::key), and its texture's (cvc_ue_image::key). */
	uint64 MeshKey = 0;
	uint64 TextureKey = 0;
	/** An instances node's look, placed in each instance's frame before its pose. */
	FTransform LookOffset;
	TArray<FTransform> Poses;
	/** The model's own paint, and whether the vehicles near the camera are in it (cvc_ue_look). */
	FLinearColor Paint = FLinearColor::White;
	bool bOwnPaint = false;
	/** Its hubs (x, y, z), for when the document gives no wheels, and its wheel on the right hand side. */
	TArray<double> Hubs;
	FTransform RightWheel;
	TArray<FTransform> WheelPoses;
	/** As last drawn: where the renderer takes each instance to have moved from. */
	TArray<FTransform> LastPoses;
	TArray<FTransform> LastWheelPoses;
	/** Placed this frame, and so moving until a frame in which it is not. */
	bool bPlaced = false;
	bool bMoving = false;
	/** A lines node's segments in its own frame: pairs of points, and each point's colour. */
	TArray<FVector> LinePoints;
	TArray<FLinearColor> LineColors;
};

/**
 * An Ariadne document's scene in an Unreal world. It owns the runtime (cvc_ue.dll) that runs the
 * document and each frame ticks it, takes what changed in its scene and applies it to the
 * components below: the scene's nodes, its light rig as a sun with a sky, and a camera that is
 * where the document's main camera is.
 */
UCLASS(NotPlaceable, Transient)
class ARIADNESCENE_API AAriadneSceneActor : public AActor
{
	GENERATED_BODY()

public:
	AAriadneSceneActor();
	/** Defined where FAriadneRuntime is known; the generated one would not be. */
	AAriadneSceneActor(FVTableHelper& Helper);
	virtual ~AAriadneSceneActor() override;

	/** The world's document; spawned when it has none and bSpawn. */
	static AAriadneSceneActor* Find(UWorld* World, bool bSpawn);

	/** Run Document (an .ari path or a cvc:// URI) in place of the one before. */
	bool Open(const FString& Document, const TArray<FString>& Args);
	void Close();
	/** Set a key of the document's state, as a widget bound to it would. */
	void SetState(const FString& Key, const FString& Value);

	/**
	 * Run the document for Frames frames of 1/30 s from where it is, its data loaded first, then
	 * hold it still and save what the camera sees to File: arigl snapshot's picture of the same
	 * document after the same frames, drawn by Unreal. Quits when done, with bQuit.
	 */
	void TakeShot(const FString& File, int32 Frames, bool bQuit);

	/**
	 * Run the document live for Seconds of wall time, its data loaded and a few seconds past first, and
	 * log the frame rate: frames a second, and how long frames, the GPU and the document's own part
	 * took; and how far the vehicles' wheels, as they are drawn, are from rolling where they go.
	 * Quits when done, with bQuit.
	 */
	void Measure(float Seconds, bool bQuit);

	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	// What cvc_ue_drain hands over.
	void ApplyStage(const cvc_ue_stage& Stage);
	void ApplyRemoved(uint64 Id);
	void ApplyChanged(const cvc_ue_node& Node, uint32 What);
	void ApplyCamera(const cvc_ue_camera& View);

private:
	enum class EShotPhase : uint8
	{
		None,
		Settling, // the document held still while the renderer catches up
		Saving,   // the screenshot asked for
	};

	void Drain();
	bool AdvanceShot();
	void AdvanceMeasure(double DocumentSeconds);
	void MeasureWheels();
	void UpdateAspect();
	void UpdateCamera();
	void UpdateVisibility();
	void UpdateLines();
	void SettleInstances();
	void SetUpMaterial(FAriadneSceneNode& Node, const cvc_ue_material& Material);
	void SetLevels(FAriadneSceneNode& Node);
	void ApplyMesh(FAriadneSceneNode& Node, const cvc_ue_mesh& Mesh);
	void ApplyLook(FAriadneSceneNode& Node, const cvc_ue_look& Look);
	void ApplyInstances(FAriadneSceneNode& Node, const cvc_ue_instances& Instances);
	void ApplyLines(FAriadneSceneNode& Node, const cvc_ue_lines& Lines, const cvc_ue_material& Material);
	bool HasShownTags(const FAriadneSceneNode& Node) const;

	/** What the document's nodes hang from. */
	UPROPERTY()
	TObjectPtr<USceneComponent> SceneRoot;
	UPROPERTY()
	TObjectPtr<UCameraComponent> Camera;
	UPROPERTY()
	TObjectPtr<UDirectionalLightComponent> Sun;
	UPROPERTY()
	TObjectPtr<USkyLightComponent> SkyLight;
	UPROPERTY()
	TObjectPtr<USkyAtmosphereComponent> Sky;
	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Background;
	UPROPERTY()
	TObjectPtr<ULineBatchComponent> Lines;

	UPROPERTY()
	TMap<uint64, FAriadneSceneNode> Nodes;

	/** The master material and its translucent and unlit instances (Content/Materials). */
	UPROPERTY()
	TObjectPtr<UMaterialInterface> OpaqueMaterial;
	UPROPERTY()
	TObjectPtr<UMaterialInterface> TranslucentMaterial;
	UPROPERTY()
	TObjectPtr<UMaterialInterface> UnlitMaterial;
	UPROPERTY()
	TObjectPtr<UMaterialInterface> BackgroundMaterial;

	TUniquePtr<FAriadneRuntime> Runtime;
	TArray<FString> ShowTags, HideTags;
	bool bVisibilityChanged = false;
	bool bLinesChanged = false;
	bool bViewTaken = false;

	double VerticalFov = 30.0;
	double Aspect = 0.0;
	bool bParallel = false;
	double ParallelScale = 1.0;
	/** What the stage's lights add up to on level ground, as libcvc counts them: out of the sun, in it. */
	float InShade = 0.0f;
	float InSun = 0.0f;

	EShotPhase Shot = EShotPhase::None;
	FString ShotFile;
	int32 ShotWait = 0;
	bool bShotQuits = false;

	/** What Measure has: wall times (s), and each frame's (ms). */
	double MeasureFrom = 0.0;
	double MeasureTo = 0.0;
	double MeasureLast = 0.0;
	TArray<float> FrameTimes, GpuTimes, DocumentTimes;
	TArray<float> RollOff, SteerOff;
	TMap<uint64, TArray<FTransform>> WheelsBefore;
	bool bMeasureQuits = false;
};
