#include "AriadneConvert.h"

#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "MeshDescriptionBuilder.h"
#include "StaticMeshAttributes.h"
#include "TextureResource.h"

namespace Ariadne
{

FTransform Transform(const double* M)
{
	// Unreal's matrices act on row vectors: libcvc's columns are its rows. With S = diag(1, -1, 1),
	// the matrix is S M S.
	const double S[3] = {1.0, -1.0, 1.0};
	FMatrix Out = FMatrix::Identity;
	for (int32 Row = 0; Row < 3; ++Row)
	{
		for (int32 Col = 0; Col < 3; ++Col)
		{
			Out.M[Col][Row] = S[Row] * S[Col] * M[4 * Row + Col];
		}
		Out.M[3][Row] = S[Row] * M[4 * Row + 3] * UnitsPerMetre;
	}
	return FTransform(Out);
}

FLinearColor Linear(const float* Display)
{
	const auto Channel = [](float C) {
		C = FMath::Clamp(C, 0.0f, 1.0f);
		return C <= 0.04045f ? C / 12.92f : FMath::Pow((C + 0.055f) / 1.055f, 2.4f);
	};
	return FLinearColor(Channel(Display[0]), Channel(Display[1]), Channel(Display[2]));
}

void ToDynamicMesh(const cvc_ue_mesh& Mesh, UE::Geometry::FDynamicMesh3& Out)
{
	using namespace UE::Geometry;
	Out.Clear();
	Out.EnableAttributes();
	FDynamicMeshAttributeSet* Attributes = Out.Attributes();
	FDynamicMeshNormalOverlay* Normals = Attributes->PrimaryNormals();
	FDynamicMeshUVOverlay* UVs = Attributes->PrimaryUV();
	FDynamicMeshColorOverlay* Colors = nullptr;
	if (Mesh.colors)
	{
		Attributes->EnablePrimaryColors();
		Colors = Attributes->PrimaryColors();
	}

	// One element of each overlay a vertex, so an element's id is its vertex's.
	const auto AppendVertex = [&](uint32 V) {
		const int32 Id = Out.AppendVertex(Position(Mesh.positions + 3 * V));
		Normals->AppendElement(FVector3f(Direction(Mesh.normals + 3 * V)));
		UVs->AppendElement(Mesh.uvs ? FVector2f(Mesh.uvs[2 * V], 1.0f - Mesh.uvs[2 * V + 1])
									: FVector2f::ZeroVector);
		if (Colors)
		{
			const float* C = Mesh.colors + 3 * V;
			Colors->AppendElement(FVector4f(C[0], C[1], C[2], 1.0f));
		}
		return Id;
	};
	for (uint32 V = 0; V < Mesh.vertex_count; ++V)
	{
		AppendVertex(V);
	}
	for (uint32 I = 0; I + 2 < Mesh.index_count; I += 3)
	{
		const uint32* T = Mesh.indices + I;
		if (T[0] == T[1] || T[1] == T[2] || T[0] == T[2])
		{
			continue;
		}
		FIndex3i Triangle(T[0], T[1], T[2]);
		int32 Id = Out.AppendTriangle(Triangle);
		if (Id < 0)
		{
			// An edge with two triangles already, or the same triangle again (both sides of a leaf):
			// FDynamicMesh3 holds neither, so this one gets vertices of its own.
			Triangle = FIndex3i(AppendVertex(T[0]), AppendVertex(T[1]), AppendVertex(T[2]));
			Id = Out.AppendTriangle(Triangle);
		}
		if (Id >= 0)
		{
			Normals->SetTriangle(Id, Triangle);
			UVs->SetTriangle(Id, Triangle);
			if (Colors)
			{
				Colors->SetTriangle(Id, Triangle);
			}
		}
	}
}

UStaticMesh* ToStaticMesh(UObject* Outer, const cvc_ue_mesh& Mesh, UMaterialInterface* Material)
{
	if (Mesh.index_count < 3)
	{
		return nullptr;
	}
	FMeshDescription Description;
	FStaticMeshAttributes(Description).Register();
	FMeshDescriptionBuilder Builder;
	Builder.SetMeshDescription(&Description);
	Builder.SetNumUVLayers(1);
	const FName Slot(TEXT("Material"));
	const FPolygonGroupID Group = Builder.AppendPolygonGroup(Slot);
	TArray<FVertexInstanceID> Instances;
	Instances.Reserve(Mesh.vertex_count);
	for (uint32 V = 0; V < Mesh.vertex_count; ++V)
	{
		const FVertexInstanceID Id = Builder.AppendInstance(Builder.AppendVertex(Position(Mesh.positions + 3 * V)));
		const FVector Normal = Direction(Mesh.normals + 3 * V);
		FVector Tangent, Binormal;
		Normal.FindBestAxisVectors(Tangent, Binormal);
		Builder.SetInstanceTangentSpace(Id, Normal, Tangent, 1.0f);
		Builder.SetInstanceUV(Id, Mesh.uvs ? FVector2D(Mesh.uvs[2 * V], 1.0 - Mesh.uvs[2 * V + 1])
										   : FVector2D::ZeroVector, 0);
		// The build takes linear colours and keeps them as display values: those the document gave.
		const FLinearColor C = Mesh.colors ? Linear(Mesh.colors + 3 * V) : FLinearColor::White;
		Builder.SetInstanceColor(Id, FVector4f(C.R, C.G, C.B, Mesh.tints ? Mesh.tints[V] : 1.0f));
		Instances.Add(Id);
	}
	for (uint32 I = 0; I + 2 < Mesh.index_count; I += 3)
	{
		const uint32* T = Mesh.indices + I;
		if (T[0] != T[1] && T[1] != T[2] && T[0] != T[2])
		{
			Builder.AppendTriangle(Instances[T[0]], Instances[T[1]], Instances[T[2]], Group);
		}
	}

	UStaticMesh* Out = NewObject<UStaticMesh>(Outer, NAME_None, RF_Transient);
	Out->GetStaticMaterials().Add(FStaticMaterial(Material, Slot, Slot));
	UStaticMesh::FBuildMeshDescriptionsParams Params;
	Params.bMarkPackageDirty = false;
	Params.bCommitMeshDescription = false;
	Params.bFastBuild = true;
	if (!Out->BuildFromMeshDescriptions({&Description}, Params))
	{
		return nullptr;
	}
	return Out;
}

UTexture2D* ToTexture(UObject* Outer, const cvc_ue_image& Image)
{
	if (Image.width <= 0 || Image.height <= 0 || !Image.rgba)
	{
		return nullptr;
	}
	UTexture2D* Texture = UTexture2D::CreateTransient(Image.width, Image.height, PF_R8G8B8A8);
	if (!Texture)
	{
		return nullptr;
	}
	Texture->SRGB = true;
	Texture->Filter = TF_Trilinear;
	Texture->AddressX = TA_Wrap; // as libcvc's renderer repeats one
	Texture->AddressY = TA_Wrap;
	Texture->NeverStream = true;

	FTexturePlatformData* Data = Texture->GetPlatformData();
	TArray<uint8> Level(Image.rgba, int64(4) * Image.width * Image.height);
	int32 W = Image.width, H = Image.height;
	for (int32 Mip = 0;; ++Mip)
	{
		if (Mip > 0)
		{
			// Half the size each way, each texel the mean of the up to four under it.
			const int32 NextW = FMath::Max(1, W / 2), NextH = FMath::Max(1, H / 2);
			TArray<uint8> Next;
			Next.SetNumUninitialized(4 * NextW * NextH);
			for (int32 Y = 0; Y < NextH; ++Y)
			{
				const uint8* A = Level.GetData() + int64(4) * W * FMath::Min(2 * Y, H - 1);
				const uint8* B = Level.GetData() + int64(4) * W * FMath::Min(2 * Y + 1, H - 1);
				uint8* To = Next.GetData() + int64(4) * NextW * Y;
				for (int32 X = 0; X < NextW; ++X)
				{
					const int32 X0 = 4 * FMath::Min(2 * X, W - 1), X1 = 4 * FMath::Min(2 * X + 1, W - 1);
					for (int32 C = 0; C < 4; ++C)
					{
						*To++ = uint8((A[X0 + C] + A[X1 + C] + B[X0 + C] + B[X1 + C] + 2) / 4);
					}
				}
			}
			Level = MoveTemp(Next);
			W = NextW;
			H = NextH;
			FTexture2DMipMap* Map = new FTexture2DMipMap(W, H, 1);
			Data->Mips.Add(Map);
			Map->BulkData.Lock(LOCK_READ_WRITE);
			FMemory::Memcpy(Map->BulkData.Realloc(Level.Num()), Level.GetData(), Level.Num());
			Map->BulkData.Unlock();
		}
		else
		{
			FTexture2DMipMap& Map = Data->Mips[0];
			FMemory::Memcpy(Map.BulkData.Lock(LOCK_READ_WRITE), Level.GetData(), Level.Num());
			Map.BulkData.Unlock();
		}
		if (W == 1 && H == 1)
		{
			break;
		}
	}
	Texture->UpdateResource();
	return Texture;
}

} // namespace Ariadne
