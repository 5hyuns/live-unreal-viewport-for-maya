// LuvAbcCache - reads a Maya GPU cache (an Alembic file) frame by frame, as
// Maya values (cm, Maya's axes, Maya's triangle order and UVs), so the
// replica turns it into a streamed mesh exactly like a mesh Maya sends.
//
// The file is read by UE's Alembic library with no axis conversion. Every
// polygon mesh of the file is merged into one mesh (hierarchy transforms
// applied), as Maya draws the cache. Maya time T (seconds) shows the file's
// sample at frame round(T * file frame rate), held at the first and last.
#pragma once

#include "CoreMinimal.h"
#include "UObject/StrongObjectPtr.h"

class FAbcFile;
class UAbcImportSettings;

struct FLuvAbcFrame
{
	int32 FrameIndex = 0;
	uint64 TopologyHash = 0;   // indices and UVs; positions and normals change alone
	uint32 NumVertices = 0;
	TArray<float> Positions;   // xyz per vertex
	TArray<float> Normals;     // xyz per vertex
	TArray<float> UV0;         // uv per vertex, Maya's V (runs up)
	TArray<uint32> Indices;    // triangles, Maya's order
	float BoundsMin[3] = {};
	float BoundsMax[3] = {};
};

class FLuvAbcCache
{
public:
	FLuvAbcCache();
	~FLuvAbcCache();

	// Opens the file; OutError says why when it cannot be read.
	bool Open(const FString& Path, FString& OutError);
	bool IsOpen() const { return File != nullptr; }
	const FString& Path() const { return FilePath; }

	// The file frame Maya time Seconds shows.
	int32 FrameIndexAt(double Seconds) const;
	int32 FirstFrame() const { return StartFrame; }
	int32 LastFrame() const { return EndFrame; }
	float FramesPerSecond() const;

	// Reads the frame Maya time Seconds shows. False when nothing is open or
	// the frame has no visible geometry.
	bool ReadAt(double Seconds, FLuvAbcFrame& Out);

private:
	void Close();

	FString FilePath;
	FAbcFile* File = nullptr;
	TStrongObjectPtr<UAbcImportSettings> Settings;
	int32 StartFrame = 0;
	int32 EndFrame = 0;
};
