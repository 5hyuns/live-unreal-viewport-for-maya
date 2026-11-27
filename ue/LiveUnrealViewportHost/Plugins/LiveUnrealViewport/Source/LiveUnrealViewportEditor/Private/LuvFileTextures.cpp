#include "LuvFileTextures.h"

#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/Paths.h"
#include "TextureCompiler.h"
#include "UObject/Package.h"

bool FLuvFileTextures::IsFilePath(const FString& Text)
{
	if (Text.Len() >= 3 && FChar::IsAlpha(Text[0]) && Text[1] == TEXT(':') && (Text[2] == TEXT('/') || Text[2] == TEXT('\\')))
	{
		return true;
	}
	return Text.StartsWith(TEXT("\\\\")) || Text.StartsWith(TEXT("//"));
}

FLuvFileTextures::FLook FLuvFileTextures::FLook::Like(const UTexture* Texture)
{
	FLook Look;
	if (Texture)
	{
		Look.bSRGB = Texture->SRGB;
		Look.Compression = Texture->CompressionSettings;
	}
	return Look;
}

FString FLuvFileTextures::KeyOf(const FString& File)
{
	FString Key = FPaths::ConvertRelativePathToFull(File);
	FPaths::NormalizeFilename(Key);
	return Key;
}

TSet<FString> FLuvFileTextures::Changed() const
{
	TSet<FString> Out;
	for (const TPair<FString, FEntry>& Pair : Entries)
	{
		if (IFileManager::Get().GetTimeStamp(*Pair.Key) != Pair.Value.Stamp)
		{
			Out.Add(Pair.Key);
		}
	}
	return Out;
}

UTexture2D* FLuvFileTextures::Get(const FString& File, const FLook& Look, FString& Error)
{
	const FString Key = KeyOf(File);
	const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*Key);
	if (Stamp == FDateTime::MinValue())
	{
		Error = FString::Printf(TEXT("file '%s' not found"), *File);
		Entries.Remove(Key);  // not watched while it is gone
		return nullptr;
	}
	if (FEntry* Found = Entries.Find(Key); Found && Found->Stamp == Stamp && Found->Look == Look && Found->Texture)
	{
		return Found->Texture;
	}

	FImage Image;
	if (!FImageUtils::LoadImage(*Key, Image))
	{
		Error = FString::Printf(TEXT("cannot read '%s' as an image (png, jpg, exr, tga, bmp, tif, hdr)"), *File);
		// A file caught while it is being written: the last good texture
		// stays, and the next change of the file is read again.
		if (FEntry* Last = Entries.Find(Key))
		{
			Last->Stamp = Stamp;
		}
		return nullptr;
	}

	// Built as an import would build it: from source pixels, so the editor
	// makes the mipmaps, in the colour space the parameter expects.
	UTexture2D* Texture = NewObject<UTexture2D>(GetTransientPackage(), NAME_None, RF_Transient);
	Texture->Source.Init(Image);
	Texture->SRGB = Look.bSRGB;
	Texture->CompressionSettings = Look.Compression;
	// Kept uncompressed: the pixels are the file's, as Maya shows them (block
	// compression blurs small or saturated detail), and nothing waits for an
	// encoder when the file changes.
	Texture->CompressionNone = true;
	Texture->MipGenSettings = TMGS_FromTextureGroup;
	Texture->PostEditChange();
	// Drawn in the next frame, so a playblast frame never shows it half built.
	FTextureCompilingManager::Get().FinishCompilation({Texture});

	FEntry& Entry = Entries.FindOrAdd(Key);
	Entry.Stamp = Stamp;
	Entry.Look = Look;
	Entry.Texture = Texture;
	++BuildCount;
	return Texture;
}

void FLuvFileTextures::AddReferencedObjects(FReferenceCollector& Collector)
{
	for (TPair<FString, FEntry>& Pair : Entries)
	{
		Collector.AddReferencedObject(Pair.Value.Texture);
	}
}
