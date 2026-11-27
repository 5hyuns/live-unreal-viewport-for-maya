#include "LuvAbcCache.h"

#include "AbcFile.h"
#include "AbcImporter.h"
#include "AbcImportSettings.h"
#include "AbcUtilities.h"
#include "GeometryCacheMeshData.h"
#include "HAL/FileManager.h"
#include "Hash/CityHash.h"
#include "UObject/StrongObjectPtr.h"

FLuvAbcCache::FLuvAbcCache() = default;

FLuvAbcCache::~FLuvAbcCache()
{
	Close();
}

void FLuvAbcCache::Close()
{
	delete File;
	File = nullptr;
	Settings.Reset();
	FilePath.Reset();
	StartFrame = EndFrame = 0;
}

bool FLuvAbcCache::Open(const FString& Path, FString& OutError)
{
	Close();
	if (!IFileManager::Get().FileExists(*Path))
	{
		OutError = FString::Printf(TEXT("no such file: %s"), *Path);
		return false;
	}
	File = new FAbcFile(Path);
	if (File->Open() != AbcImportError_NoError)
	{
		OutError = FString::Printf(TEXT("not a readable Alembic file: %s"), *Path);
		Close();
		return false;
	}
	// Maya's values: no axis change, no UV flip.
	Settings.Reset(NewObject<UAbcImportSettings>());
	Settings->ImportType = EAlembicImportType::GeometryCache;
	Settings->ConversionSettings.Preset = EAbcConversionPreset::Custom;
	Settings->ConversionSettings.Scale = FVector::OneVector;
	Settings->ConversionSettings.Rotation = FVector::ZeroVector;
	Settings->ConversionSettings.bFlipU = false;
	Settings->ConversionSettings.bFlipV = false;
	Settings->SamplingSettings.SamplingType = EAlembicSamplingType::PerFrame;
	Settings->SamplingSettings.FrameStart = 0;
	// The whole file. The library's frame range ends one past the last
	// sample; the last sample is the end of the range read here.
	Settings->SamplingSettings.FrameEnd = FMath::Max(File->GetMaxFrameIndex() - 1, 1);
	Settings->SamplingSettings.bSkipEmpty = true;
	Settings->NumThreads = 1;
	if (File->Import(Settings.Get()) != AbcImportError_NoError)
	{
		OutError = FString::Printf(TEXT("no polygon mesh could be read from %s"), *Path);
		Close();
		return false;
	}
	FilePath = Path;
	StartFrame = File->GetStartFrameIndex();
	EndFrame = FMath::Max(StartFrame, File->GetEndFrameIndex());
	return true;
}

float FLuvAbcCache::FramesPerSecond() const
{
	return File ? File->GetFramerate() : 0.0f;
}

int32 FLuvAbcCache::FrameIndexAt(double Seconds) const
{
	if (!File)
	{
		return 0;
	}
	const int32 Frame = FMath::RoundToInt32(Seconds * double(File->GetFramerate()));
	return FMath::Clamp(Frame, StartFrame, EndFrame);
}

bool FLuvAbcCache::ReadAt(double Seconds, FLuvAbcFrame& Out)
{
	if (!File)
	{
		return false;
	}
	Out.FrameIndex = FrameIndexAt(Seconds);
	FGeometryCacheMeshData Mesh;
	FAbcUtilities::GetFrameMeshData(*File, Out.FrameIndex, Mesh, 0);
	const int32 NumVertices = Mesh.Positions.Num();
	if (NumVertices == 0 || Mesh.Indices.Num() == 0)
	{
		return false;
	}

	Out.NumVertices = uint32(NumVertices);
	Out.Positions.SetNumUninitialized(NumVertices * 3);
	Out.Normals.SetNumUninitialized(NumVertices * 3);
	Out.UV0.SetNumZeroed(NumVertices * 2);
	FBox3f Bounds(ForceInit);
	for (int32 V = 0; V < NumVertices; ++V)
	{
		const FVector3f& P = Mesh.Positions[V];
		Out.Positions[V * 3 + 0] = P.X;
		Out.Positions[V * 3 + 1] = P.Y;
		Out.Positions[V * 3 + 2] = P.Z;
		Bounds += P;
		const FVector3f N = Mesh.TangentsZ.IsValidIndex(V) ? Mesh.TangentsZ[V].ToFVector3f() : FVector3f::UpVector;
		Out.Normals[V * 3 + 0] = N.X;
		Out.Normals[V * 3 + 1] = N.Y;
		Out.Normals[V * 3 + 2] = N.Z;
		if (Mesh.TextureCoordinates.IsValidIndex(V))
		{
			Out.UV0[V * 2 + 0] = Mesh.TextureCoordinates[V].X;
			Out.UV0[V * 2 + 1] = Mesh.TextureCoordinates[V].Y;
		}
	}
	// The library gives each triangle clockwise seen from outside (in the
	// file's right-handed axes); Maya's order is counter-clockwise.
	Out.Indices = Mesh.Indices;
	for (int32 T = 0; T + 2 < Out.Indices.Num(); T += 3)
	{
		Swap(Out.Indices[T + 1], Out.Indices[T + 2]);
	}
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		Out.BoundsMin[Axis] = Bounds.Min[Axis];
		Out.BoundsMax[Axis] = Bounds.Max[Axis];
	}
	uint64 Hash = CityHash64(reinterpret_cast<const char*>(Out.Indices.GetData()), Out.Indices.Num() * sizeof(uint32));
	Hash = CityHash64WithSeed(reinterpret_cast<const char*>(Out.UV0.GetData()), Out.UV0.Num() * sizeof(float), Hash);
	Out.TopologyHash = Hash ^ uint64(NumVertices);
	return true;
}
