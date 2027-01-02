// From cvc_ue.h's frame to Unreal's: right-handed metres with +z up to left-handed centimetres with
// +z up, (x, y, z) to 100 (x, -y, z). Mirroring y turns each triangle's winding over, and Unreal's
// front faces wind the other way from libcvc's, so indices keep their order.
#pragma once

#include "CoreMinimal.h"
#include "cvc_ue.h"

namespace UE::Geometry
{
class FDynamicMesh3;
}
class UStaticMesh;
class UTexture2D;
class UMaterialInterface;

namespace Ariadne
{
constexpr double UnitsPerMetre = 100.0;

template <typename T>
FVector Position(const T* P)
{
	return FVector(P[0], -P[1], P[2]) * UnitsPerMetre;
}

template <typename T>
FVector Direction(const T* D)
{
	return FVector(D[0], -D[1], D[2]);
}

/** A row-major 4x4 on column vectors (libcvc's) as an Unreal transform. */
FTransform Transform(const double* RowMajor);

/** A display (sRGB) colour as linear light. */
FLinearColor Linear(const float* Display);

/** `Mesh` for a UDynamicMeshComponent: its vertex colours stay display values, as the materials read them. */
void ToDynamicMesh(const cvc_ue_mesh& Mesh, UE::Geometry::FDynamicMesh3& Out);

/**
 * `Mesh` as a transient static mesh, for instances to share. Its vertex colours stay display values,
 * with each vertex's tint as their alpha. Null when it has no triangles.
 */
UStaticMesh* ToStaticMesh(UObject* Outer, const cvc_ue_mesh& Mesh, UMaterialInterface* Material);

/** `Image` as a transient sRGB texture with its mips. Null when it is empty. */
UTexture2D* ToTexture(UObject* Outer, const cvc_ue_image& Image);
} // namespace Ariadne
