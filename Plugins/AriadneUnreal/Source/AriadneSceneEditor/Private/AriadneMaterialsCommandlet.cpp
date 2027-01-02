#include "AriadneMaterialsCommandlet.h"

#include "Engine/Texture2D.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionDivide.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMax.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionPerInstanceCustomData.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionPower.h"
#include "Materials/MaterialExpressionSaturate.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionScreenPosition.h"
#include "Materials/MaterialExpressionSubtract.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogAriadneMaterials, Log, All);

namespace
{
using Lib = UMaterialEditingLibrary;

FString PathOf(const TCHAR* Name)
{
	return FString::Printf(TEXT("/AriadneUnreal/Materials/%s"), Name);
}

// The asset as it is, or a new one.
template <typename T>
T* Asset(const TCHAR* Name)
{
	const FString Path = PathOf(Name);
	if (FPackageName::DoesPackageExist(Path))
	{
		if (T* Found = LoadObject<T>(nullptr, *(Path + TEXT(".") + Name)))
		{
			return Found;
		}
	}
	return NewObject<T>(CreatePackage(*Path), Name, RF_Public | RF_Standalone);
}

bool Save(UObject* Object)
{
	UPackage* Package = Object->GetPackage();
	Package->MarkPackageDirty();
	const FString File =
		FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	const bool bSaved = UPackage::SavePackage(Package, Object, *File, Args);
	UE_LOG(LogAriadneMaterials, Display, TEXT("%s %s"), bSaved ? TEXT("saved") : TEXT("could not save"), *File);
	return bSaved;
}

// A material's nodes, wired as they are made.
struct FGraph
{
	UMaterial* Material;

	template <typename T>
	T* Node() const
	{
		return CastChecked<T>(Lib::CreateMaterialExpression(Material, T::StaticClass()));
	}
	UMaterialExpressionScalarParameter* Scalar(const TCHAR* Name, float Default) const
	{
		UMaterialExpressionScalarParameter* P = Node<UMaterialExpressionScalarParameter>();
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}
	UMaterialExpressionVectorParameter* Vector(const TCHAR* Name, const FLinearColor& Default) const
	{
		UMaterialExpressionVectorParameter* P = Node<UMaterialExpressionVectorParameter>();
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}
	UMaterialExpression* Multiply(UMaterialExpression* A, UMaterialExpression* B) const
	{
		UMaterialExpressionMultiply* M = Node<UMaterialExpressionMultiply>();
		M->A.Connect(0, A);
		M->B.Connect(0, B);
		return M;
	}
	UMaterialExpression* Lerp(UMaterialExpression* A, UMaterialExpression* B, UMaterialExpression* Alpha) const
	{
		UMaterialExpressionLinearInterpolate* L = Node<UMaterialExpressionLinearInterpolate>();
		L->A.Connect(0, A);
		L->B.Connect(0, B);
		L->Alpha.Connect(0, Alpha);
		return L;
	}
	// A display colour as linear light.
	UMaterialExpression* ToLinear(UMaterialExpression* Display) const
	{
		UMaterialExpressionPower* P = Node<UMaterialExpressionPower>();
		P->Base.Connect(0, Display);
		P->ConstExponent = 2.2f;
		return P;
	}
	void Output(UMaterialExpression* From, EMaterialProperty To) const
	{
		verify(Lib::ConnectMaterialProperty(From, FString(), To));
	}
};

UMaterial* MakeMaster()
{
	UMaterial* Material = Asset<UMaterial>(TEXT("M_Ariadne"));
	Lib::DeleteAllMaterialExpressions(Material);
	Material->BlendMode = BLEND_Opaque;
	Material->SetShadingModel(MSM_DefaultLit);
	Material->TwoSided = true; // libcvc's renderer draws both sides of every surface
	Material->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
	Material->bUsedWithInstancedStaticMeshes = true;

	const FGraph G{Material};
	// The surface's own colour: its material's, or each vertex's, or each instance's.
	UMaterialExpressionPerInstanceCustomData3Vector* Instance =
		G.Node<UMaterialExpressionPerInstanceCustomData3Vector>();
	Instance->DataIndex = 0;
	Instance->ConstDefaultValue = FLinearColor::White;
	UMaterialExpressionConstant3Vector* White = G.Node<UMaterialExpressionConstant3Vector>();
	White->Constant = FLinearColor::White;
	UMaterialExpressionVertexColor* Vertex = G.Node<UMaterialExpressionVertexColor>();
	UMaterialExpression* VertexLinear = G.ToLinear(Vertex);
	UMaterialExpression* UseVertex = G.Scalar(TEXT("UseVertexColor"), 0.0f);
	UMaterialExpression* Own =
		G.Lerp(G.Vector(TEXT("Color"), FLinearColor(0.6f, 0.6f, 0.6f)), VertexLinear, UseVertex);
	// An instance's colour is the paint of the vertices that are tinted (their alpha): their own
	// colours shade it. A vehicle model may have paint of its own, which is what those near the camera
	// are in: to PaintFades away, and no more at twice that. 0: none.
	UMaterialExpression* Fades = G.Scalar(TEXT("PaintFades"), 0.0f);
	UMaterialExpressionSubtract* Past = G.Node<UMaterialExpressionSubtract>();
	Past->A.Connect(0, G.Node<UMaterialExpressionPixelDepth>());
	Past->B.Connect(0, Fades);
	UMaterialExpressionMax* Over = G.Node<UMaterialExpressionMax>();
	Over->A.Connect(0, Fades);
	Over->ConstB = 1e-3f;
	UMaterialExpressionDivide* Share = G.Node<UMaterialExpressionDivide>();
	Share->A.Connect(0, Past);
	Share->B.Connect(0, Over);
	UMaterialExpressionSaturate* Far = G.Node<UMaterialExpressionSaturate>();
	Far->Input.Connect(0, Share);
	UMaterialExpression* Paint = G.Lerp(G.Vector(TEXT("Paint"), FLinearColor::White), G.ToLinear(Instance), Far);
	UMaterialExpressionMultiply* Tinted = G.Node<UMaterialExpressionMultiply>();
	Tinted->A.Connect(0, G.Scalar(TEXT("UseInstanceColor"), 0.0f));
	Tinted->B.Connect(4, Vertex); // its alpha
	Own = G.Lerp(Own, G.Multiply(Paint, G.Lerp(White, VertexLinear, UseVertex)), Tinted);

	UMaterialExpressionTextureSampleParameter2D* Texture = G.Node<UMaterialExpressionTextureSampleParameter2D>();
	Texture->ParameterName = TEXT("Texture");
	Texture->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
	Texture->SamplerType = SAMPLERTYPE_Color;
	UMaterialExpression* Base = G.Multiply(
		G.Multiply(Own, G.Lerp(White, Texture, G.Scalar(TEXT("UseTexture"), 0.0f))),
		G.Scalar(TEXT("Albedo"), 1.0f));
	G.Output(Base, MP_BaseColor);

	G.Output(G.Scalar(TEXT("Metallic"), 0.0f), MP_Metallic);
	G.Output(G.Scalar(TEXT("Specular"), 0.5f), MP_Specular);
	G.Output(G.Scalar(TEXT("Roughness"), 0.6f), MP_Roughness);
	G.Output(G.Scalar(TEXT("Opacity"), 1.0f), MP_Opacity);

	// What it glows with, and (unlit) its colour as it is.
	UMaterialExpressionAdd* Glow = G.Node<UMaterialExpressionAdd>();
	Glow->A.Connect(0, G.Vector(TEXT("Emissive"), FLinearColor::Black));
	Glow->B.Connect(0, G.Multiply(Base, G.Scalar(TEXT("EmitColor"), 0.0f)));
	G.Output(Glow, MP_EmissiveColor);

	Lib::RecompileMaterial(Material);
	return Material;
}

// A document's background: its two (display) colours, one at the top of the picture and one at the
// bottom, whatever the camera looks at.
UMaterial* MakeBackground()
{
	UMaterial* Material = Asset<UMaterial>(TEXT("M_AriadneBackground"));
	Lib::DeleteAllMaterialExpressions(Material);
	Material->SetShadingModel(MSM_Unlit);
	Material->TwoSided = true; // seen from inside its sphere
	// Not a sky to Unreal: the sky light would then see this mesh's sky in place of the atmosphere's.
	Material->bIsSky = false;

	const FGraph G{Material};
	UMaterialExpressionComponentMask* Down = G.Node<UMaterialExpressionComponentMask>();
	Down->Input.Connect(0, G.Node<UMaterialExpressionScreenPosition>()); // ViewportUV
	Down->R = false;
	Down->G = true;
	G.Output(G.ToLinear(G.Lerp(G.Vector(TEXT("Top"), FLinearColor(0.6f, 0.7f, 0.9f)),
				 G.Vector(TEXT("Bottom"), FLinearColor(0.9f, 0.9f, 0.9f)), Down)),
		MP_EmissiveColor);
	Lib::RecompileMaterial(Material);
	return Material;
}

UMaterialInstanceConstant* MakeInstance(const TCHAR* Name, UMaterial* Master)
{
	UMaterialInstanceConstant* Instance = Asset<UMaterialInstanceConstant>(Name);
	Lib::SetMaterialInstanceParent(Instance, Master);
	return Instance;
}
} // namespace

int32 UAriadneMaterialsCommandlet::Main(const FString& Params)
{
	UMaterial* Master = MakeMaster();

	UMaterialInstanceConstant* Translucent = MakeInstance(TEXT("MI_AriadneTranslucent"), Master);
	Translucent->BasePropertyOverrides.bOverride_BlendMode = true;
	Translucent->BasePropertyOverrides.BlendMode = BLEND_Translucent;
	Lib::UpdateMaterialInstance(Translucent);

	UMaterialInstanceConstant* Unlit = MakeInstance(TEXT("MI_AriadneUnlit"), Master);
	Unlit->BasePropertyOverrides.bOverride_ShadingModel = true;
	Unlit->BasePropertyOverrides.ShadingModel = MSM_Unlit;
	Unlit->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("EmitColor")), 1.0f);
	Lib::UpdateMaterialInstance(Unlit);

	return Save(Master) && Save(Translucent) && Save(Unlit) && Save(MakeBackground()) ? 0 : 1;
}
