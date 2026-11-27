#include "LuvMeshData.h"

#include "Async/ParallelFor.h"

namespace LuvMeshConvert
{
namespace
{
FVector3f ToUE(const float* V, LuvCoords::EMayaUp Up)
{
	return LuvCoords::VectorToUE(FVector3f(V[0], V[1], V[2]), Up);
}

// Vertices per task when a frame is converted on several threads.
constexpr int32 kVerticesPerTask = 16384;

// Maya's index order is UE's too (see LuvCoords.h).
void CopyIndices(std::span<const uint32> In, TArray<uint32>& Out)
{
	Out.SetNumUninitialized(int32(In.size()));
	if (!In.empty())
	{
		FMemory::Memcpy(Out.GetData(), In.data(), In.size() * sizeof(uint32));
	}
}
}  // namespace

FVector3f AnyTangent(const FVector3f& N)
{
	const FVector3f Helper = FMath::Abs(N.Z) < 0.9f ? FVector3f(0, 0, 1) : FVector3f(1, 0, 0);
	return FVector3f::CrossProduct(Helper, N).GetSafeNormal();
}

void Topology(LuvCoords::EMayaUp Up, uint64 Hash, uint32 NumVertices, std::span<const uint32> Indices,
	std::span<const float> UV0, std::span<const luv::protocol::MeshSection> Sections, const float BoundsMin[3],
	const float BoundsMax[3], FLuvMeshTopologyData& Out, std::span<const float> UV1, std::span<const float> Colors)
{
	Out.Hash = Hash;
	Out.NumVertices = NumVertices;
	CopyIndices(Indices, Out.Indices);

	Out.UV0.SetNumUninitialized(int32(NumVertices));
	for (uint32 V = 0; V < NumVertices; ++V)
	{
		const bool bHave = UV0.size() >= size_t(V) * 2 + 2;
		Out.UV0[V] = bHave ? FVector2f(UV0[V * 2], 1.0f - UV0[V * 2 + 1]) : FVector2f::ZeroVector;
	}

	Out.UV1.Reset();
	if (UV1.size() >= size_t(NumVertices) * 2 && NumVertices > 0)
	{
		Out.UV1.SetNumUninitialized(int32(NumVertices));
		for (uint32 V = 0; V < NumVertices; ++V)
		{
			Out.UV1[V] = FVector2f(UV1[V * 2], 1.0f - UV1[V * 2 + 1]);
		}
	}

	Out.Colors.Reset();
	if (Colors.size() >= size_t(NumVertices) * 4 && NumVertices > 0)
	{
		Out.Colors.SetNumUninitialized(int32(NumVertices));
		for (uint32 V = 0; V < NumVertices; ++V)
		{
			const float* C = &Colors[size_t(V) * 4];
			Out.Colors[V] = FLinearColor(C[0], C[1], C[2], C[3]).QuantizeRound();
		}
	}

	Out.Sections.Reset(int32(Sections.size()));
	for (const luv::protocol::MeshSection& S : Sections)
	{
		Out.Sections.Add({S.materialSlotId, S.firstIndex, S.indexCount});
	}

	Out.LocalBounds = FBox3f(ForceInit);
	Out.LocalBounds += ToUE(BoundsMin, Up);
	Out.LocalBounds += ToUE(BoundsMax, Up);
}

void Frame(LuvCoords::EMayaUp Up, uint64 Hash, uint32 NumVertices, std::span<const float> Positions,
	std::span<const float> Normals, std::span<const float> Tangents, std::span<const uint32> Indices, FLuvMeshFrameData& Out)
{
	Out.Hash = Hash;
	Out.Positions.SetNumUninitialized(int32(NumVertices));
	Out.TangentX.SetNumUninitialized(int32(NumVertices));
	Out.TangentY.SetNumUninitialized(int32(NumVertices));
	Out.TangentZ.SetNumUninitialized(int32(NumVertices));
	Out.LocalBounds = FBox3f(ForceInit);
	const bool bTangents = Tangents.size() >= size_t(NumVertices) * 4;
	// Vertices are independent; each task also keeps the bounds of its range.
	const int32 Tasks = FMath::DivideAndRoundUp(int32(NumVertices), kVerticesPerTask);
	TArray<FBox3f> TaskBounds;
	TaskBounds.Init(FBox3f(ForceInit), Tasks);
	ParallelFor(Tasks, [&](int32 Task)
	{
		const uint32 Begin = uint32(Task) * kVerticesPerTask;
		const uint32 End = FMath::Min(NumVertices, Begin + kVerticesPerTask);
		FBox3f& Bounds = TaskBounds[Task];
		for (uint32 V = Begin; V < End; ++V)
		{
			const FVector3f P = ToUE(&Positions[V * 3], Up);
			Out.Positions[V] = P;
			Bounds += P;

			const FVector3f N = ToUE(&Normals[V * 3], Up).GetSafeNormal(UE_SMALL_NUMBER, FVector3f(0, 0, 1));
			FVector3f X, Y;
			if (bTangents)
			{
				// The basis change is a reflection, so the bitangent sign flips.
				X = ToUE(&Tangents[V * 4], Up);
				X = (X - N * FVector3f::DotProduct(X, N)).GetSafeNormal(UE_SMALL_NUMBER, AnyTangent(N));
				const float Sign = Tangents[V * 4 + 3] < 0.0f ? 1.0f : -1.0f;
				Y = FVector3f::CrossProduct(N, X) * Sign;
			}
			else
			{
				X = AnyTangent(N);
				Y = FVector3f::CrossProduct(N, X);
			}
			Out.TangentX[V] = X;
			Out.TangentY[V] = Y;
			Out.TangentZ[V] = N;
		}
	});
	for (const FBox3f& Bounds : TaskBounds)
	{
		Out.LocalBounds += Bounds;
	}
	if (Indices.empty())
	{
		Out.Indices.Reset();
	}
	else
	{
		CopyIndices(Indices, Out.Indices);
	}
}
void UvTangents(TConstArrayView<FVector2f> UV0, TConstArrayView<uint32> Indices, FLuvMeshFrameData& Frame)
{
	const int32 NumVertices = Frame.Positions.Num();
	if (UV0.Num() < NumVertices || Frame.TangentZ.Num() != NumVertices)
	{
		return;
	}
	TArray<FVector3f> SumU, SumV;
	SumU.Init(FVector3f::ZeroVector, NumVertices);
	SumV.Init(FVector3f::ZeroVector, NumVertices);
	for (int32 I = 0; I + 2 < Indices.Num(); I += 3)
	{
		const uint32 A = Indices[I], B = Indices[I + 1], C = Indices[I + 2];
		if (A >= uint32(NumVertices) || B >= uint32(NumVertices) || C >= uint32(NumVertices))
		{
			continue;
		}
		const FVector3f E1 = Frame.Positions[B] - Frame.Positions[A];
		const FVector3f E2 = Frame.Positions[C] - Frame.Positions[A];
		const FVector2f D1 = UV0[B] - UV0[A];
		const FVector2f D2 = UV0[C] - UV0[A];
		const float Det = D1.X * D2.Y - D2.X * D1.Y;
		if (FMath::Abs(Det) < 1e-12f)
		{
			continue;
		}
		// The gradients of U and V over the triangle; weighting by the
		// triangle's area (not dividing by |Det|) lets big triangles count more.
		const float S = Det > 0.0f ? 1.0f : -1.0f;
		const FVector3f DU = (E1 * D2.Y - E2 * D1.Y) * S;
		const FVector3f DV = (E2 * D1.X - E1 * D2.X) * S;
		for (const uint32 V : {A, B, C})
		{
			SumU[V] += DU;
			SumV[V] += DV;
		}
	}
	const int32 Tasks = FMath::DivideAndRoundUp(NumVertices, kVerticesPerTask);
	ParallelFor(Tasks, [&](int32 Task)
	{
		const int32 Begin = Task * kVerticesPerTask;
		const int32 End = FMath::Min(NumVertices, Begin + kVerticesPerTask);
		for (int32 V = Begin; V < End; ++V)
		{
			const FVector3f N = Frame.TangentZ[V];
			const FVector3f X = SumU[V] - N * FVector3f::DotProduct(SumU[V], N);
			if (X.SizeSquared() < 1e-20f)
			{
				continue;
			}
			const FVector3f T = X.GetUnsafeNormal();
			const FVector3f Y = FVector3f::CrossProduct(N, T);
			Frame.TangentX[V] = T;
			Frame.TangentY[V] = FVector3f::DotProduct(Y, SumV[V]) < 0.0f ? -Y : Y;
		}
	});
}
}  // namespace LuvMeshConvert
