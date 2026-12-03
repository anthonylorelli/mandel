#pragma once
#include "FractalConfig.h"
#include "MandelbrotBla.h"
#include <atomic>
#include <cstdint>
#include <vector>

namespace Mandelbrot
{
    struct DeepReferenceState
    {
        double refPosX{ 0.0 };
        double refPosY{ 0.0 };
        int refLen{ 0 };
        double refCxDouble{ 0.0 };
        double refCyDouble{ 0.0 };
        uint64_t orbitVersion{ 0 };
        const ComplexOrbitPoint* orbit{ nullptr };
        const detail::BlaTable* mandelbrotBla{ nullptr };
    };

    // High-precision reference orbit generator, cross-frame/band cache, 8x8 candidate
    // search, and Mandelbrot BLA table cache for deep-zoom perturbation rendering.
    class DeepReferenceCache
    {
    public:
        void SetMovieHint(
            double maxZoom,
            const BigFloat* anchorX = nullptr,
            const BigFloat* anchorY = nullptr) noexcept;

        void ClearMovieHint() noexcept;
        void Invalidate() noexcept;

        void Prepare(
            const FractalConfig& config,
            ExecutionMode executionMode,
            const std::atomic<bool>* cancelToken = nullptr);

        bool Ensure(
            const FractalConfig& config,
            const BigFloat& centerX,
            const BigFloat& centerY,
            ExecutionMode executionMode,
            DeepReferenceState& outState,
            const std::atomic<bool>* cancelToken = nullptr);

    private:
        struct EnsureContext
        {
            FractalType type{ FractalType::Mandelbrot };
            bool hasDualMemory{ false };
            bool supportsBla{ false };
            int width{ 0 };
            int height{ 0 };
            int maxIter{ 0 };
            double clampedZoom{ 1.0 };
            double spanX{ 0.0 };
            double spanY{ 0.0 };
            double stepX{ 0.0 };
            double stepY{ 0.0 };
            double centerPosX{ 0.0 };
            double centerPosY{ 0.0 };
            int activeLimbs{ 4 };
            bool samePreparedGrid{ false };
            double maxReuseDiffX{ 0.0 };
            double maxReuseDiffY{ 0.0 };
            const BigFloat* centerX{ nullptr };
            const BigFloat* centerY{ nullptr };
        };

        struct CandidateOrbitState
        {
            BigFloat refCx{};
            BigFloat refCy{};
            BigFloat endZx{};
            BigFloat endZy{};
            double refPosX{ 0.0 };
            double refPosY{ 0.0 };
            int orbitLen{ 0 };
            int computedMaxIter{ 0 };
            int activeLimbs{ 4 };
            double searchZoom{ 0.0 };
            bool escaped{ false };
        };

        static int StepBigFloatOrbit(
            FractalType type,
            bool hasDualMemory,
            const BigFloat& cRefX,
            const BigFloat& cRefY,
            int startM,
            int targetMaxIter,
            BigFloat& ioZx,
            BigFloat& ioZy,
            std::vector<ComplexOrbitPoint>& outOrbit,
            bool& outEscaped,
            int orbitLimbs,
            const std::atomic<bool>* cancelToken);

        bool TryReuseOrExtendOrbit(
            const EnsureContext& ctx,
            double& outRefPosX,
            double& outRefPosY,
            int& outBestRefLen,
            const std::atomic<bool>* cancelToken,
            bool& outCanceled);

        bool ComputeInitialReferenceOrbit(
            const EnsureContext& ctx,
            int initTargetMaxIter,
            int freshLimbs,
            CandidateOrbitState& outCandidate,
            const std::atomic<bool>* cancelToken);

        bool SearchBestCandidate8x8(
            const EnsureContext& ctx,
            int initTargetMaxIter,
            int freshLimbs,
            CandidateOrbitState& ioCandidate,
            const std::atomic<bool>* cancelToken);

        bool EnsureBlaTable(
            const EnsureContext& ctx,
            ExecutionMode executionMode,
            double refPosX,
            double refPosY,
            int bestRefLen,
            const std::atomic<bool>* cancelToken);

        int m_minActiveLimbs{ 0 };
        bool m_hasPreferredAnchor{ false };
        BigFloat m_anchorX{};
        BigFloat m_anchorY{};
        bool m_hasCachedOrbit{ false };
        FractalType m_cachedType{ FractalType::Mandelbrot };
        BigFloat m_cachedRefX{};
        BigFloat m_cachedRefY{};
        BigFloat m_cachedEndZx{};
        BigFloat m_cachedEndZy{};
        int m_cachedActiveLimbs{ 0 };
        int m_cachedRefLen{ 0 };
        int m_cachedMaxIter{ 0 };
        double m_cachedSearchZoom{ 0.0 };
        bool m_cachedEscaped{ false };
        std::vector<ComplexOrbitPoint> m_cachedOrbit;
        uint64_t m_cachedOrbitVersion{ 0 };
        detail::BlaTable m_cachedMandelbrotBla{};
        uint64_t m_cachedBlaVersion{ 0 };
        int m_cachedBlaRefLen{ 0 };
        double m_cachedBlaCMax{ 0.0 };
        double m_preparedStepX{ 0.0 };
        double m_preparedSpanX{ 0.0 };
        double m_preparedSpanY{ 0.0 };
    };
}
