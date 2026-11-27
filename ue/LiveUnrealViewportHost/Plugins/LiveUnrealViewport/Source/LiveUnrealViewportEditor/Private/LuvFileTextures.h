// Image files on disk (the texture files of a Maya scene) as transient
// textures, so a texture parameter can name a file as well as a UE asset.
//
// A texture is built like an imported one (mipmaps, the colour space and
// kind asked for, but uncompressed), kept while its file stays the same and built
// again when the file's time stamp changes. Nothing is saved to the project.
#pragma once

#include "CoreMinimal.h"
#include "Engine/TextureDefines.h"
#include "UObject/GCObject.h"

class UTexture;
class UTexture2D;

class FLuvFileTextures : public FGCObject
{
public:
	// True for a path on disk (a drive letter or a network path), false for
	// a UE object path such as /Game/Textures/T_Wood.T_Wood.
	static bool IsFilePath(const FString& Text);

	// How the texture is built: as the parameter's default texture is (an
	// sRGB colour map, a linear mask, a normal map), or as a colour map when
	// the parameter has no default.
	struct FLook
	{
		bool bSRGB = true;
		TextureCompressionSettings Compression = TC_Default;
		static FLook Like(const UTexture* Texture);
		bool operator==(const FLook& O) const { return bSRGB == O.bSRGB && Compression == O.Compression; }
	};

	// The texture of File, ready to draw. Null when the file cannot be read,
	// with the reason in Error.
	UTexture2D* Get(const FString& File, const FLook& Look, FString& Error);

	// The key a file is kept under: its full path with / separators.
	static FString KeyOf(const FString& File);

	// Files in use whose time stamp on disk differs from the one they were
	// built from (or that are gone).
	TSet<FString> Changed() const;

	// Textures built so far (tests).
	int32 Builds() const { return BuildCount; }

	void Clear() { Entries.Empty(); }

	// FGCObject
	virtual void AddReferencedObjects(FReferenceCollector& Collector) override;
	virtual FString GetReferencerName() const override { return TEXT("FLuvFileTextures"); }

private:
	struct FEntry
	{
		FDateTime Stamp;
		FLook Look;
		TObjectPtr<UTexture2D> Texture = nullptr;
	};
	TMap<FString, FEntry> Entries;  // by full path, with / separators
	int32 BuildCount = 0;
};
