#pragma once
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Mandelbrot
{
    enum class FractalType
    {
        Mandelbrot = 0,
        BurningShip,
        Tricorn,
        Celtic,
        Buffalo,
        CubicMultibrot,
        Phoenix,
        Newton
    };

    struct FractalDescriptor
    {
        FractalType type;
        const wchar_t* displayName;
        const char* jsonKey;
        const wchar_t* juliaDisplayName;
        std::span<const char* const> cliAliases;
        std::span<const char* const> juliaAliases;
        double degree;               // 2.0 or 3.0
        double invLnDegree;          // 1.0 / ln(degree)
        bool supportsJulia;          // Mandelbrot, BurningShip
        bool supportsOrbitColoring;  // all except Newton
        bool isNewtonBasin;          // Newton
        bool hasDualMemory;          // Phoenix
        bool supportsGpuPerturb;     // Mandelbrot, Tricorn, BurningShip, Buffalo
        bool supportsBla;            // Mandelbrot
    };

    const std::array<FractalDescriptor, 8>& GetAllFractalDescriptors() noexcept;
    const FractalDescriptor& GetFractalDescriptor(FractalType type) noexcept;
    bool TryParseFractalType(std::string_view token, FractalType& outType, std::optional<bool>& outImpliedJulia);

    std::wstring GetFractalTypeName(FractalType type);
    const std::vector<FractalType>& GetAllFractalTypes();

    struct BookmarkLocation
    {
        std::wstring name;
        std::wstring description;
        double centerX;
        double centerY;
        double zoom;
        int maxIterations;
    };

    const std::vector<BookmarkLocation>& GetBookmarks(FractalType type = FractalType::Mandelbrot);
}
