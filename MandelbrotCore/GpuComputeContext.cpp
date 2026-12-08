#include "GpuFractalSolverImpl.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace Mandelbrot
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        using namespace detail;

        // Precompiled DXBC (cs_5_0, /O3) shader bytecode headers generated at build time by <FxCompile>.
        #include "ShallowPrimary.h"
        #include "ShallowSubpixels.h"
        #include "LdsPrimary.h"
        #include "LdsSubpixels.h"
        #include "LdsBlaPrimary.h"
        #include "LdsBlaSubpixels.h"
        #include "LdsBlaStage0.h"
        #include "LdsBlaResume.h"
        #include "LdsBlaSubStage0.h"
        #include "LdsBlaSubResume.h"
        #include "DeepExpPrimary.h"
        #include "DeepExpSubpixels.h"
        #include "DeepExpStage0.h"
        #include "DeepExpResume.h"
        #include "DeepExpSubStage0.h"
        #include "DeepExpSubResume.h"
        #include "PostDetectBoundaries.h"
        #include "PostBuildIndirect.h"
        #include "PostBuildActiveIndirect.h"
        #include "PostResolveAndBlend.h"
        #include "PostShutterMotionBlur.h"

        struct ShaderBytecodeSpan
        {
            const void* data;
            size_t size;
        };

        constexpr std::array<ShaderBytecodeSpan, kGpuShaderCount> kPrebuiltShaders{ {
            { g_ShallowPrimary,          sizeof(g_ShallowPrimary) },
            { g_ShallowSubpixels,        sizeof(g_ShallowSubpixels) },
            { g_LdsPrimary,              sizeof(g_LdsPrimary) },
            { g_LdsSubpixels,            sizeof(g_LdsSubpixels) },
            { g_LdsBlaPrimary,           sizeof(g_LdsBlaPrimary) },
            { g_LdsBlaSubpixels,         sizeof(g_LdsBlaSubpixels) },
            { g_LdsBlaStage0,            sizeof(g_LdsBlaStage0) },
            { g_LdsBlaResume,            sizeof(g_LdsBlaResume) },
            { g_LdsBlaSubStage0,         sizeof(g_LdsBlaSubStage0) },
            { g_LdsBlaSubResume,         sizeof(g_LdsBlaSubResume) },
            { g_DeepExpPrimary,          sizeof(g_DeepExpPrimary) },
            { g_DeepExpSubpixels,        sizeof(g_DeepExpSubpixels) },
            { g_DeepExpStage0,           sizeof(g_DeepExpStage0) },
            { g_DeepExpResume,           sizeof(g_DeepExpResume) },
            { g_DeepExpSubStage0,        sizeof(g_DeepExpSubStage0) },
            { g_DeepExpSubResume,        sizeof(g_DeepExpSubResume) },
            { g_PostDetectBoundaries,    sizeof(g_PostDetectBoundaries) },
            { g_PostBuildIndirect,       sizeof(g_PostBuildIndirect) },
            { g_PostBuildActiveIndirect, sizeof(g_PostBuildActiveIndirect) },
            { g_PostResolveAndBlend,     sizeof(g_PostResolveAndBlend) },
            { g_PostShutterMotionBlur,   sizeof(g_PostShutterMotionBlur) }
        } };

        size_t GrowCapacityBytes(size_t currentBytes, size_t neededBytes) noexcept
        {
            if (neededBytes <= currentBytes) return currentBytes;
            if (neededBytes >= 64ULL * 1024 * 1024) return neededBytes;
            const size_t grown = std::max(neededBytes, currentBytes + (currentBytes >> 1) + 4096);
            return std::min(grown, kD3D11SafeMaxBufferBytes);
        }

        int64_t ToSteadyNs(std::chrono::steady_clock::time_point tp) noexcept
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(tp.time_since_epoch()).count();
        }
    }

    // -------------------------------------------------------------------------
    // GpuDeviceContext
    // -------------------------------------------------------------------------

    bool GpuDeviceContext::CreateDeviceAndSharedBuffers() noexcept
    {
        const D3D_FEATURE_LEVEL featureLevels[]{ D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
        D3D_FEATURE_LEVEL flOut{};

        auto tryAdapter = [&](IDXGIAdapter1* adapter) noexcept -> bool
        {
            if (!adapter) return false;
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc))) return false;
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) return false;
            if (SUCCEEDED(D3D11CreateDevice(
                adapter,
                D3D_DRIVER_TYPE_UNKNOWN,
                nullptr,
                D3D11_CREATE_DEVICE_SINGLETHREADED,
                featureLevels,
                static_cast<UINT>(std::size(featureLevels)),
                D3D11_SDK_VERSION,
                &device,
                &flOut,
                &context)))
            {
                usingSoftwareAdapter.store(false, std::memory_order_release);
                return true;
            }
            return false;
        };

        ComPtr<IDXGIFactory1> factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && factory)
        {
            ComPtr<IDXGIFactory6> factory6;
            if (SUCCEEDED(factory.As(&factory6)) && factory6)
            {
                for (UINT idx = 0;; ++idx)
                {
                    ComPtr<IDXGIAdapter1> adapter;
                    if (factory6->EnumAdapterByGpuPreference(
                            idx, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) == DXGI_ERROR_NOT_FOUND)
                    {
                        break;
                    }
                    if (tryAdapter(adapter.Get())) break;
                }
            }
            if (!device)
            {
                for (UINT idx = 0;; ++idx)
                {
                    ComPtr<IDXGIAdapter1> adapter;
                    if (factory->EnumAdapters1(idx, &adapter) == DXGI_ERROR_NOT_FOUND) break;
                    if (tryAdapter(adapter.Get())) break;
                }
            }
        }

        if (!device && allowSoftwareAdapter)
        {
            if (SUCCEEDED(D3D11CreateDevice(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                D3D11_CREATE_DEVICE_SINGLETHREADED,
                featureLevels,
                static_cast<UINT>(std::size(featureLevels)),
                D3D11_SDK_VERSION,
                &device,
                &flOut,
                &context)))
            {
                usingSoftwareAdapter.store(true, std::memory_order_release);
            }
        }

        if (!device || !context)
        {
            return false;
        }

        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = kGpuConstantBufferBytes;
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&cbDesc, nullptr, &constantBuffer)))
        {
            return false;
        }

        D3D11_BUFFER_DESC metaDesc{};
        metaDesc.ByteWidth = 32 * 8;
        metaDesc.Usage = D3D11_USAGE_DYNAMIC;
        metaDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        metaDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        metaDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        metaDesc.StructureByteStride = 8;
        if (FAILED(device->CreateBuffer(&metaDesc, nullptr, &blaMetaBuf)))
        {
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC metaSrvDesc{};
        metaSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        metaSrvDesc.Buffer.NumElements = 32;
        if (FAILED(device->CreateShaderResourceView(blaMetaBuf.Get(), &metaSrvDesc, &blaMetaSrv)))
        {
            return false;
        }

        D3D11_BUFFER_DESC indirectDesc{};
        indirectDesc.ByteWidth = 16;
        indirectDesc.Usage = D3D11_USAGE_DEFAULT;
        indirectDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        indirectDesc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC indirectUavDesc{};
        indirectUavDesc.Format = DXGI_FORMAT_R32_UINT;
        indirectUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        indirectUavDesc.Buffer.NumElements = 4;
        if (FAILED(device->CreateBuffer(&indirectDesc, nullptr, &indirectArgsBuf)) ||
            FAILED(device->CreateUnorderedAccessView(indirectArgsBuf.Get(), &indirectUavDesc, &indirectArgsUav)))
        {
            return false;
        }

        return true;
    }

    void GpuDeviceContext::MarkAvailable() noexcept
    {
        recoveryBackoffSec = 2;
        nextRecoveryAttempt = {};
        nextRecoverySteadyNs.store(0, std::memory_order_release);
        available.store(true, std::memory_order_release);
    }

    void GpuDeviceContext::RecordRecoveryBackoff() noexcept
    {
        nextRecoveryAttempt = std::chrono::steady_clock::now() + std::chrono::seconds(recoveryBackoffSec);
        nextRecoverySteadyNs.store(ToSteadyNs(nextRecoveryAttempt), std::memory_order_release);
        recoveryBackoffSec = std::min<uint32_t>(30u, recoveryBackoffSec * 2u);
    }

    void GpuDeviceContext::UnbindComputeResources() noexcept
    {
        if (!context) return;
        ID3D11UnorderedAccessView* nullUavs[6]{};
        context->CSSetUnorderedAccessViews(0, 6, nullUavs, nullptr);
        ID3D11ShaderResourceView* nullSrvs[9]{};
        context->CSSetShaderResources(0, 9, nullSrvs);
    }

    void GpuDeviceContext::Release() noexcept
    {
        available.store(false, std::memory_order_release);
        usingSoftwareAdapter.store(false, std::memory_order_release);

        for (auto& s : shaders) s.Reset();
        constantBuffer.Reset();
        indirectArgsBuf.Reset();
        indirectArgsUav.Reset();
        blaMetaBuf.Reset();
        blaMetaSrv.Reset();
        context.Reset();
        device.Reset();
    }

    // -------------------------------------------------------------------------
    // GpuBufferPool
    // -------------------------------------------------------------------------

    bool GpuBufferPool::InitializeFixedBuffers(ID3D11Device* device) noexcept
    {
        if (!device) return false;

        D3D11_BUFFER_DESC counterDesc{};
        counterDesc.ByteWidth = 16;
        counterDesc.Usage = D3D11_USAGE_DEFAULT;
        counterDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;

        D3D11_UNORDERED_ACCESS_VIEW_DESC counterUavDesc{};
        counterUavDesc.Format = DXGI_FORMAT_R32_UINT;
        counterUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        counterUavDesc.Buffer.NumElements = 4;

        D3D11_SHADER_RESOURCE_VIEW_DESC counterSrvDesc{};
        counterSrvDesc.Format = DXGI_FORMAT_R32_UINT;
        counterSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        counterSrvDesc.Buffer.NumElements = 4;

        if (FAILED(device->CreateBuffer(&counterDesc, nullptr, &subCounterBuf)) ||
            FAILED(device->CreateUnorderedAccessView(subCounterBuf.Get(), &counterUavDesc, &subCounterUav)) ||
            FAILED(device->CreateShaderResourceView(subCounterBuf.Get(), &counterSrvDesc, &subCounterSrv)))
        {
            return false;
        }

        for (int i = 0; i < 2; ++i)
        {
            if (FAILED(device->CreateBuffer(&counterDesc, nullptr, &activeCountBuf[i])) ||
                FAILED(device->CreateUnorderedAccessView(activeCountBuf[i].Get(), &counterUavDesc, &activeCountUav[i])) ||
                FAILED(device->CreateShaderResourceView(activeCountBuf[i].Get(), &counterSrvDesc, &activeCountSrv[i])))
            {
                return false;
            }
        }

        return true;
    }

    void GpuBufferPool::Release() noexcept
    {
        outItersBuf.Reset(); outItersStaging.Reset(); outItersUav.Reset(); outItersSrv.Reset();
        outItersCapElems = 0; outItersStagingCapBytes = 0;

        subIdxBuf.Reset(); subIdxSrv.Reset(); subIdxCapElems = 0;

        subOutBuf.Reset(); subOutStaging.Reset(); subOutUav.Reset(); subOutSrv.Reset();
        subOutCapFloats = 0; subOutStagingCapBytes = 0;

        subCounterBuf.Reset(); subCounterStaging.Reset(); subCounterUav.Reset(); subCounterSrv.Reset();
        subCounterStagingCapBytes = 0;

        activeStateBuf.Reset(); activeStateUav.Reset(); activeStateCapElems = 0;
        activeCycleBuf.Reset(); activeCycleUav.Reset(); activeCycleCapElems = 0;

        for (int i = 0; i < 2; ++i)
        {
            activeIdxBuf[i].Reset(); activeIdxUav[i].Reset(); activeIdxSrv[i].Reset();
            activeIdxCapElems[i] = 0;
            activeCountBuf[i].Reset(); activeCountUav[i].Reset(); activeCountSrv[i].Reset();
        }

        gpuSubIdxBuf.Reset(); gpuSubIdxUav.Reset(); gpuSubIdxSrv.Reset(); gpuSubIdxCapElems = 0;

        pixelSubInfoBuf.Reset(); pixelSubInfoStaging.Reset(); pixelSubInfoUav.Reset(); pixelSubInfoSrv.Reset();
        pixelSubInfoCapElems = 0; pixelSubInfoStagingCapBytes = 0;
    }

    // -------------------------------------------------------------------------
    // GpuPerturbResources
    // -------------------------------------------------------------------------

    void GpuPerturbResources::Release() noexcept
    {
        colCoordsBuf.Reset(); rowCoordsBuf.Reset(); colCoordsSrv.Reset(); rowCoordsSrv.Reset();
        colCoordsCapFloats = 0; rowCoordsCapFloats = 0;

        colCoordsExpBuf.Reset(); rowCoordsExpBuf.Reset(); colCoordsExpSrv.Reset(); rowCoordsExpSrv.Reset();
        colCoordsExpCapElems = 0; rowCoordsExpCapElems = 0;
        hasUploadedCols = false;

        orbitFastBuf.Reset(); orbitFastSrv.Reset(); orbitFastCapElems = 0;
        orbitFullBuf.Reset(); orbitFullSrv.Reset(); orbitFullCapElems = 0;
        blaF32Buf.Reset(); blaF32Srv.Reset(); blaF32CapElems = 0;
        blaExpBuf.Reset(); blaExpSrv.Reset(); blaExpCapElems = 0;

        uploadedCachePtr = nullptr;
        uploadedOrbitVersion = 0;
        uploadedRefLen = -1;
        uploadedHasDeepExpOrbit = false;

        uploadedBlaCachePtr = nullptr;
        uploadedBlaOrbitVersion = 0;
        uploadedBlaRefLen = -1;
        uploadedBlaCMax = 0.0;
        uploadedBlaForceDeepExp = false;
        uploadedHasBlaF32 = false;
        uploadedHasBlaExp = false;
        blaBuilder.Clear();
    }

    // -------------------------------------------------------------------------
    // GpuMovieFrameState
    // -------------------------------------------------------------------------

    bool GpuMovieFrameState::InitializeFixedBuffers(ID3D11Device* device) noexcept
    {
        if (!device) return false;

        D3D11_BUFFER_DESC lutDesc{};
        lutDesc.ByteWidth = static_cast<UINT>(kPaletteLutSize * sizeof(uint32_t));
        lutDesc.Usage = D3D11_USAGE_DYNAMIC;
        lutDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        lutDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        D3D11_SHADER_RESOURCE_VIEW_DESC lutSrvDesc{};
        lutSrvDesc.Format = DXGI_FORMAT_R32_UINT;
        lutSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        lutSrvDesc.Buffer.NumElements = static_cast<UINT>(kPaletteLutSize);
        if (FAILED(device->CreateBuffer(&lutDesc, nullptr, &paletteLutBuf)) ||
            FAILED(device->CreateShaderResourceView(paletteLutBuf.Get(), &lutSrvDesc, &paletteLutSrv)))
        {
            return false;
        }

        D3D11_BUFFER_DESC histDesc{};
        histDesc.ByteWidth = static_cast<UINT>(kHistogramCdfSize * sizeof(float));
        histDesc.Usage = D3D11_USAGE_DYNAMIC;
        histDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        histDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        D3D11_SHADER_RESOURCE_VIEW_DESC histSrvDesc{};
        histSrvDesc.Format = DXGI_FORMAT_R32_FLOAT;
        histSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        histSrvDesc.Buffer.NumElements = static_cast<UINT>(kHistogramCdfSize);
        if (FAILED(device->CreateBuffer(&histDesc, nullptr, &histCdfBuf)) ||
            FAILED(device->CreateShaderResourceView(histCdfBuf.Get(), &histSrvDesc, &histCdfSrv)))
        {
            return false;
        }

        return true;
    }

    void GpuMovieFrameState::ResetActiveFrame() noexcept
    {
        movieFullFrameAccum = false;
        movieShutterBlur = false;
        movieFrameWidth = 0;
        movieFrameHeight = 0;
    }

    void GpuMovieFrameState::Release() noexcept
    {
        paletteLutBuf.Reset(); paletteLutSrv.Reset(); uploadedLutHash = 0; hasUploadedLut = false;
        histCdfBuf.Reset(); histCdfSrv.Reset(); uploadedHistHash = 0; hasUploadedHist = false;

        accumPixelsBuf.Reset(); accumPixelsStaging.Reset(); accumPixelsUav.Reset(); accumPixelsSrv.Reset();
        accumPixelsCapElems = 0; accumPixelsStagingCapBytes = 0;
        ResetActiveFrame();

        shutterPixelsBuf.Reset(); shutterPixelsUav.Reset(); shutterPixelsCapElems = 0;
    }

    // -------------------------------------------------------------------------
    // GpuFractalSolver::Impl
    // -------------------------------------------------------------------------

    GpuFractalSolver::Impl::Impl(bool allowSoftware)
    {
        dev.allowSoftwareAdapter = allowSoftware;
        if (!InitializeDeviceLocked())
        {
            dev.nextRecoveryAttempt = std::chrono::steady_clock::now() + std::chrono::seconds(dev.recoveryBackoffSec);
            dev.nextRecoverySteadyNs.store(ToSteadyNs(dev.nextRecoveryAttempt), std::memory_order_release);
        }
    }

    void GpuFractalSolver::Impl::ReleaseDeviceResourcesLocked() noexcept
    {
        movie.Release();
        perturb.Release();
        buffers.Release();
        dev.Release();
    }

    bool GpuFractalSolver::Impl::InitializeDeviceLocked() noexcept
    {
        ReleaseDeviceResourcesLocked();

        if (!dev.CreateDeviceAndSharedBuffers() ||
            !buffers.InitializeFixedBuffers(dev.device.Get()) ||
            !movie.InitializeFixedBuffers(dev.device.Get()))
        {
            ReleaseDeviceResourcesLocked();
            return false;
        }

        dev.MarkAvailable();
        return true;
    }

    bool GpuFractalSolver::Impl::TryRecoverDeviceLocked() noexcept
    {
        if (dev.available.load(std::memory_order_acquire)) return true;
        const auto now = std::chrono::steady_clock::now();
        if (now < dev.nextRecoveryAttempt) return false;
        if (InitializeDeviceLocked()) return true;
        dev.RecordRecoveryBackoff();
        return false;
    }

    bool GpuFractalSolver::Impl::EnsureAvailableWithRecovery() noexcept
    {
        if (dev.available.load(std::memory_order_acquire)) return true;
        const int64_t nowNs = ToSteadyNs(std::chrono::steady_clock::now());
        if (nowNs < dev.nextRecoverySteadyNs.load(std::memory_order_acquire))
        {
            return false;
        }
        std::lock_guard lock(dev.mutex);
        return TryRecoverDeviceLocked();
    }

    bool GpuFractalSolver::Impl::CanSupportConfig(const FractalConfig& config) const noexcept
    {
        if (!dev.available.load(std::memory_order_acquire) || config.width <= 0 || config.height <= 0 || config.maxIterations < 0 ||
            !std::isfinite(config.zoom) || !(config.zoom > 0.0))
        {
            return false;
        }

        const auto& desc = GetFractalDescriptor(config.fractalType);

        if (config.juliaSet)
        {
            if (config.zoom >= GpuPerturbationThreshold) return false;
            if (!std::isfinite(config.CenterX()) || !std::isfinite(config.CenterY())) return false;
            if (!desc.supportsJulia) return false;
            const double jx = config.juliaX.ToDouble();
            const double jy = config.juliaY.ToDouble();
            if (!std::isfinite(jx) || !std::isfinite(jy)) return false;
            const double bailout2 = std::max(16.0, 4.0 * std::hypot(jx, jy));
            return std::isfinite(bailout2) && bailout2 <= 1e18;
        }

        if (config.zoom < GpuPerturbationThreshold)
        {
            return std::isfinite(config.CenterX()) && std::isfinite(config.CenterY());
        }

        if (!desc.supportsGpuPerturb) return false;

        switch (config.fractalType)
        {
        case FractalType::Mandelbrot:
            if (config.coloringMode != ColoringMode::EscapeTime ||
                config.interiorColoringMode != InteriorColoringMode::Solid)
                return !NeedsGpuDeepExp(config.zoom, config.width);
            return config.zoom <= MaxZoom;
        case FractalType::Tricorn:
            return config.zoom < kGpuTricornMaxZoom;
        case FractalType::BurningShip:
        case FractalType::Buffalo:
            return config.zoom < DeepZoomThreshold;
        case FractalType::Celtic:
        case FractalType::CubicMultibrot:
        case FractalType::Phoenix:
        case FractalType::Newton:
            return false;
        }
        return false;
    }

    bool GpuFractalSolver::Impl::EnsureBufferImpl(
        size_t neededElems,
        UINT elemBytes,
        DXGI_FORMAT format,
        bool structured,
        bool dynamicUpload,
        ComPtr<ID3D11Buffer>& buf,
        ComPtr<ID3D11UnorderedAccessView>* uav,
        ComPtr<ID3D11ShaderResourceView>* srv,
        size_t& capElems)
    {
        if (neededElems <= capElems && buf && (!uav || *uav) && (!srv || *srv)) return true;
        const size_t currentBytes = capElems * elemBytes;
        const size_t neededBytes = std::max<size_t>(1, neededElems) * elemBytes;
        if (neededBytes > kD3D11SafeMaxBufferBytes) return false;
        const size_t allocBytes = GrowCapacityBytes(currentBytes, neededBytes);
        const size_t allocElems = allocBytes / elemBytes;

        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>(allocElems * elemBytes);
        desc.Usage = dynamicUpload ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = dynamicUpload ? D3D11_CPU_ACCESS_WRITE : 0u;
        desc.BindFlags =
            (uav ? D3D11_BIND_UNORDERED_ACCESS : 0u) |
            (srv ? D3D11_BIND_SHADER_RESOURCE : 0u);
        if (structured)
        {
            desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            desc.StructureByteStride = elemBytes;
        }

        ComPtr<ID3D11Buffer> newBuf;
        if (FAILED(dev.device->CreateBuffer(&desc, nullptr, &newBuf)))
        {
            CheckDeviceLost();
            return false;
        }

        const DXGI_FORMAT viewFormat = structured ? DXGI_FORMAT_UNKNOWN : format;

        ComPtr<ID3D11UnorderedAccessView> newUav;
        if (uav)
        {
            D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
            uavDesc.Format = viewFormat;
            uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            uavDesc.Buffer.NumElements = static_cast<UINT>(allocElems);
            if (FAILED(dev.device->CreateUnorderedAccessView(newBuf.Get(), &uavDesc, &newUav)))
            {
                CheckDeviceLost();
                return false;
            }
        }

        ComPtr<ID3D11ShaderResourceView> newSrv;
        if (srv)
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = viewFormat;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            srvDesc.Buffer.NumElements = static_cast<UINT>(allocElems);
            if (FAILED(dev.device->CreateShaderResourceView(newBuf.Get(), &srvDesc, &newSrv)))
            {
                CheckDeviceLost();
                return false;
            }
        }

        buf = std::move(newBuf);
        if (uav) *uav = std::move(newUav);
        if (srv) *srv = std::move(newSrv);
        capElems = allocElems;
        return true;
    }

    bool GpuFractalSolver::Impl::EnsureTypedSrvBuffer(
        size_t neededElems,
        UINT elemBytes,
        DXGI_FORMAT format,
        ComPtr<ID3D11Buffer>& buf,
        ComPtr<ID3D11ShaderResourceView>& srv,
        size_t& capElems)
    {
        return EnsureBufferImpl(neededElems, elemBytes, format, false, true, buf, nullptr, &srv, capElems);
    }

    bool GpuFractalSolver::Impl::EnsureStructuredSrvBuffer(
        size_t neededElems,
        UINT strideBytes,
        ComPtr<ID3D11Buffer>& buf,
        ComPtr<ID3D11ShaderResourceView>& srv,
        size_t& capElems)
    {
        return EnsureBufferImpl(neededElems, strideBytes, DXGI_FORMAT_UNKNOWN, true, true, buf, nullptr, &srv, capElems);
    }

    bool GpuFractalSolver::Impl::EnsureStructuredUavSrvBuffer(
        size_t neededElems,
        UINT strideBytes,
        ComPtr<ID3D11Buffer>& buf,
        ComPtr<ID3D11UnorderedAccessView>& uav,
        ComPtr<ID3D11ShaderResourceView>& srv,
        size_t& capElems)
    {
        return EnsureBufferImpl(neededElems, strideBytes, DXGI_FORMAT_UNKNOWN, true, false, buf, &uav, &srv, capElems);
    }

    bool GpuFractalSolver::Impl::EnsureTypedUavSrvBuffer(
        size_t neededElems,
        UINT elemBytes,
        DXGI_FORMAT format,
        ComPtr<ID3D11Buffer>& buf,
        ComPtr<ID3D11UnorderedAccessView>& uav,
        ComPtr<ID3D11ShaderResourceView>& srv,
        size_t& capElems)
    {
        return EnsureBufferImpl(neededElems, elemBytes, format, false, false, buf, &uav, &srv, capElems);
    }

    bool GpuFractalSolver::Impl::EnsureStructuredUavBuffer(
        size_t neededElems,
        UINT strideBytes,
        ComPtr<ID3D11Buffer>& buf,
        ComPtr<ID3D11UnorderedAccessView>& uav,
        size_t& capElems)
    {
        return EnsureBufferImpl(neededElems, strideBytes, DXGI_FORMAT_UNKNOWN, true, false, buf, &uav, nullptr, capElems);
    }

    bool GpuFractalSolver::Impl::EnsureStagingReadBuffer(
        size_t neededBytes,
        ComPtr<ID3D11Buffer>& stagingBuf,
        size_t& capBytes)
    {
        if (neededBytes <= capBytes && stagingBuf) return true;
        const size_t reqBytes = std::max<size_t>(4, neededBytes);
        if (reqBytes > kD3D11SafeMaxBufferBytes) return false;
        const size_t allocBytes = GrowCapacityBytes(capBytes, reqBytes);

        D3D11_BUFFER_DESC stageDesc{};
        stageDesc.ByteWidth = static_cast<UINT>(allocBytes);
        stageDesc.Usage = D3D11_USAGE_STAGING;
        stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        ComPtr<ID3D11Buffer> newStaging;
        if (FAILED(dev.device->CreateBuffer(&stageDesc, nullptr, &newStaging)))
        {
            CheckDeviceLost();
            return false;
        }

        stagingBuf = std::move(newStaging);
        capBytes = allocBytes;
        return true;
    }

    void GpuFractalSolver::Impl::CheckDeviceLost() noexcept
    {
        if (dev.device && FAILED(dev.device->GetDeviceRemovedReason()))
        {
            dev.RecordRecoveryBackoff();
            ReleaseDeviceResourcesLocked();
        }
    }

    bool GpuFractalSolver::Impl::UploadBufferDiscard(ID3D11Buffer* buf, const void* src, size_t bytes)
    {
        if (bytes == 0) return true;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(dev.context->Map(buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            CheckDeviceLost();
            return false;
        }
        std::memcpy(mapped.pData, src, bytes);
        dev.context->Unmap(buf, 0);
        return true;
    }

    bool GpuFractalSolver::Impl::EnsurePaletteLutUploaded(const uint32_t* lutData)
    {
        if (!lutData) return false;
        uint64_t hash = 14695981039346656037ULL;
        for (size_t i = 0; i < kPaletteLutSize; ++i)
        {
            hash ^= lutData[i];
            hash *= 1099511628211ULL;
        }
        if (movie.hasUploadedLut && hash == movie.uploadedLutHash)
        {
            return true;
        }
        if (!UploadBufferDiscard(movie.paletteLutBuf.Get(), lutData, kPaletteLutSize * sizeof(uint32_t)))
        {
            return false;
        }
        movie.uploadedLutHash = hash;
        movie.hasUploadedLut = true;
        return true;
    }

    bool GpuFractalSolver::Impl::EnsureHistCdfUploaded(const float* histData)
    {
        if (!histData || !movie.histCdfBuf) return false;
        uint64_t hash = 14695981039346656037ULL;
        for (size_t i = 0; i < kHistogramCdfSize; ++i)
        {
            uint32_t bits = 0;
            std::memcpy(&bits, &histData[i], sizeof(uint32_t));
            hash ^= bits;
            hash *= 1099511628211ULL;
        }
        if (movie.hasUploadedHist && hash == movie.uploadedHistHash)
        {
            return true;
        }
        if (!UploadBufferDiscard(movie.histCdfBuf.Get(), histData, kHistogramCdfSize * sizeof(float)))
        {
            return false;
        }
        movie.uploadedHistHash = hash;
        movie.hasUploadedHist = true;
        return true;
    }

    ID3D11ComputeShader* GpuFractalSolver::Impl::EnsureShader(GpuShaderId id)
    {
        const size_t idx = static_cast<size_t>(id);
        if (idx >= kGpuShaderCount)
        {
            return nullptr;
        }
        auto& slot = dev.shaders[idx];
        if (slot)
        {
            return slot.Get();
        }
        if (!dev.device)
        {
            return nullptr;
        }
        const auto& span = kPrebuiltShaders[idx];
        if (!span.data || span.size == 0)
        {
            return nullptr;
        }
        if (FAILED(dev.device->CreateComputeShader(span.data, span.size, nullptr, &slot)) || !slot)
        {
            CheckDeviceLost();
            slot.Reset();
            return nullptr;
        }
        return slot.Get();
    }

    bool GpuFractalSolver::Impl::SetPrimaryShader(GpuShaderMode mode)
    {
        GpuShaderId id = GpuShaderId::ShallowPrim;
        switch (mode)
        {
        case GpuShaderMode::Shallow:       id = GpuShaderId::ShallowPrim; break;
        case GpuShaderMode::PerturbLds:    id = GpuShaderId::LdsPrim; break;
        case GpuShaderMode::PerturbLdsBla: id = GpuShaderId::LdsBlaPrim; break;
        case GpuShaderMode::PerturbDeepExp:id = GpuShaderId::DeepExpPrim; break;
        }
        ID3D11ComputeShader* cs = EnsureShader(id);
        if (!cs) return false;
        dev.context->CSSetShader(cs, nullptr, 0);
        return true;
    }

    bool GpuFractalSolver::Impl::SetSubpixelShader(GpuShaderMode mode)
    {
        GpuShaderId id = GpuShaderId::ShallowSub;
        switch (mode)
        {
        case GpuShaderMode::Shallow:       id = GpuShaderId::ShallowSub; break;
        case GpuShaderMode::PerturbLds:    id = GpuShaderId::LdsSub; break;
        case GpuShaderMode::PerturbLdsBla: id = GpuShaderId::LdsBlaSub; break;
        case GpuShaderMode::PerturbDeepExp:id = GpuShaderId::DeepExpSub; break;
        }
        ID3D11ComputeShader* cs = EnsureShader(id);
        if (!cs) return false;
        dev.context->CSSetShader(cs, nullptr, 0);
        return true;
    }

    void GpuFractalSolver::Impl::UnbindComputeResources() noexcept
    {
        dev.UnbindComputeResources();
    }

    void GpuFractalSolver::PrecompileShaders(const std::atomic<bool>* cancelToken)
    {
        // All 21 compute shaders are precompiled at build time into embedded DXBC bytecode
        // via MSBuild <FxCompile>, eliminating runtime D3DCompile overhead and d3dcompiler_47.dll.
        (void)cancelToken;
    }
}
