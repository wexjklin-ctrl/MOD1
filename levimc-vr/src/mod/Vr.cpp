// VR spike (step 1): prove that an OpenXR session can run on the game's own Direct3D 12 device and queue.
// - We read the vtables of IDXGISwapChain::Present/Present1 and ID3D12CommandQueue::ExecuteCommandLists from a throw-away
//   device (same trick as the minimap mod) and hook them. ExecuteCommandLists tells us the game's DIRECT queue.
// - After the game has presented a while, we create an OpenXR instance/session bound to that device + queue, create one
//   swap chain per eye and, every Present, run the OpenXR frame loop. Each eye is cleared to a colour that depends on the
//   head orientation, so a headset wearer sees colours change when turning the head (proof of rendering + tracking).
// Next steps (see HANDOFF.md): alternate-eye rendering of the real game image, controllers, UI.

// LeviLamina's predefine header declares empty stand-ins for a few d3d12.h types; rename them while it is included.
#define D3D12_FEATURE_DATA_D3D12_OPTIONS LL_Stub_D3D12_FEATURE_DATA_D3D12_OPTIONS
#define D3D12_FEATURE_DATA_ARCHITECTURE LL_Stub_D3D12_FEATURE_DATA_ARCHITECTURE
#define D3D12_RAYTRACING_GEOMETRY_DESC LL_Stub_D3D12_RAYTRACING_GEOMETRY_DESC
#include "ll/api/memory/Hook.h"
#undef D3D12_FEATURE_DATA_D3D12_OPTIONS
#undef D3D12_FEATURE_DATA_ARCHITECTURE
#undef D3D12_RAYTRACING_GEOMETRY_DESC

#include "mod/Vr.h"

#include <windows.h>

#include <unknwn.h>

#include <d3d12.h>
#include <dxgi1_4.h>

#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace vr::xr {

namespace {

LogFn gLog;
void  log(std::string const& m) { if (gLog) gLog("[VR] " + m); }

using PresentFn  = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, DXGI_PRESENT_PARAMETERS const*);
using ExecFn     = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

void*      gPresentTarget = nullptr; void* gPresent1Target = nullptr; void* gExecTarget = nullptr;
PresentFn  gPresentOrig  = nullptr;
Present1Fn gPresent1Orig = nullptr;
ExecFn     gExecOrig     = nullptr;
bool       gInstalled    = false;

std::mutex                          gQMx;
std::unordered_set<ID3D12CommandQueue*> gDirectQueues, gOtherQueues;
ID3D12CommandQueue*                 gQueue = nullptr;

// ---------------------------------------------------------------- OpenXR state
enum class Stage { Waiting, Failed, Running };
Stage gStage        = Stage::Waiting;
long  gFrames       = 0;
long  gNextAttempt  = 240; // frames to wait before the first attempt (let the game finish loading)
int   gAttempts     = 0;

XrInstance      gInst    = XR_NULL_HANDLE;
XrSystemId      gSys     = XR_NULL_SYSTEM_ID;
XrSession       gSession = XR_NULL_HANDLE;
XrSpace         gSpace   = XR_NULL_HANDLE;
bool            gSessionRunning = false;
XrSwapchain     gSwap[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
std::vector<XrSwapchainImageD3D12KHR> gImages[2];
uint32_t        gW[2] = {0, 0}, gH[2] = {0, 0};
DXGI_FORMAT     gFmt = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

ID3D12Device*              gDev = nullptr;
ID3D12CommandAllocator*    gAlloc = nullptr;
ID3D12GraphicsCommandList* gList = nullptr;
ID3D12DescriptorHeap*      gRtv = nullptr;
UINT                       gRtvInc = 0;
ID3D12Fence*               gFence = nullptr;
UINT64                     gFenceVal = 0;
HANDLE                     gFenceEvt = nullptr;

long gPoseLogs = 0;

std::string rs(XrResult r) {
    char b[XR_MAX_RESULT_STRING_SIZE] = {};
    if (gInst) xrResultToString(gInst, r, b);
    if (!b[0]) return "XrResult " + std::to_string(int(r));
    return b;
}
#define XRC(call)                                                                                                   \
    do {                                                                                                            \
        XrResult r_ = (call);                                                                                       \
        if (XR_FAILED(r_)) { log(std::string(#call) + " failed: " + rs(r_)); return false; }                      \
    } while (0)

void destroyXr() {
    if (gSessionRunning && gSession) { xrEndSession(gSession); gSessionRunning = false; }
    for (auto& s : gSwap) { if (s) { xrDestroySwapchain(s); s = XR_NULL_HANDLE; } }
    gImages[0].clear(); gImages[1].clear();
    if (gSpace) { xrDestroySpace(gSpace); gSpace = XR_NULL_HANDLE; }
    if (gSession) { xrDestroySession(gSession); gSession = XR_NULL_HANDLE; }
    if (gInst) { xrDestroyInstance(gInst); gInst = XR_NULL_HANDLE; }
    if (gFenceEvt) { CloseHandle(gFenceEvt); gFenceEvt = nullptr; }
    if (gFence) { gFence->Release(); gFence = nullptr; }
    if (gRtv) { gRtv->Release(); gRtv = nullptr; }
    if (gList) { gList->Release(); gList = nullptr; }
    if (gAlloc) { gAlloc->Release(); gAlloc = nullptr; }
    if (gDev) { gDev->Release(); gDev = nullptr; }
}

bool initXr() {
    ID3D12CommandQueue* queue = nullptr;
    { std::lock_guard<std::mutex> lk(gQMx); queue = gQueue; }
    if (!queue) { log("no DIRECT queue captured yet"); return false; }
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&gDev)))) { log("queue->GetDevice failed"); return false; }
    LUID luid = gDev->GetAdapterLuid();
    log("game D3D12 device adapter LUID " + std::to_string(luid.HighPart) + ":" + std::to_string(luid.LowPart));

    // --- instance
    uint32_t extCount = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr);
    std::vector<XrExtensionProperties> exts(extCount, XrExtensionProperties{XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, extCount, &extCount, exts.data());
    bool hasD3D12 = false;
    for (auto const& e : exts) if (std::strcmp(e.extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0) hasD3D12 = true;
    log("OpenXR runtime exposes " + std::to_string(extCount) + " extensions, D3D12 support: " + (hasD3D12 ? "yes" : "NO"));
    if (!hasD3D12) return false;

    char const* enabled[] = {XR_KHR_D3D12_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo ici{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(ici.applicationInfo.applicationName, "Minecraft Bedrock VR", XR_MAX_APPLICATION_NAME_SIZE - 1);
    std::strncpy(ici.applicationInfo.engineName, "LeviLamina VR", XR_MAX_ENGINE_NAME_SIZE - 1);
    ici.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    ici.enabledExtensionCount      = 1;
    ici.enabledExtensionNames      = enabled;
    XRC(xrCreateInstance(&ici, &gInst));

    XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
    xrGetInstanceProperties(gInst, &ip);
    log(std::string("OpenXR runtime: ") + ip.runtimeName + " " + std::to_string(XR_VERSION_MAJOR(ip.runtimeVersion)) + "."
        + std::to_string(XR_VERSION_MINOR(ip.runtimeVersion)) + "." + std::to_string(XR_VERSION_PATCH(ip.runtimeVersion)));

    XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XRC(xrGetSystem(gInst, &sgi, &gSys));
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    xrGetSystemProperties(gInst, gSys, &sp);
    log(std::string("headset system: ") + sp.systemName + ", tracking orientation=" + std::to_string(sp.trackingProperties.orientationTracking)
        + " position=" + std::to_string(sp.trackingProperties.positionTracking));

    // --- graphics requirements (must be queried before creating the session)
    PFN_xrGetD3D12GraphicsRequirementsKHR getReq = nullptr;
    XRC(xrGetInstanceProcAddr(gInst, "xrGetD3D12GraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&getReq)));
    XrGraphicsRequirementsD3D12KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
    XRC(getReq(gInst, gSys, &req));
    log("runtime wants adapter LUID " + std::to_string(req.adapterLuid.HighPart) + ":" + std::to_string(req.adapterLuid.LowPart)
        + ", min feature level 0x" + std::to_string(req.minFeatureLevel));
    if (req.adapterLuid.HighPart != luid.HighPart || req.adapterLuid.LowPart != luid.LowPart)
        log("WARNING: the game renders on a different GPU than the headset runtime expects");

    // --- session
    XrGraphicsBindingD3D12KHR gb{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
    gb.device = gDev;
    gb.queue  = queue;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next     = &gb;
    sci.systemId = gSys;
    XRC(xrCreateSession(gInst, &sci, &gSession));
    log("OpenXR session created on the game's D3D12 device/queue.");

    XrReferenceSpaceCreateInfo rsi{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsi.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsi.poseInReferenceSpace.orientation.w = 1.f;
    XRC(xrCreateReferenceSpace(gSession, &rsi, &gSpace));

    // --- swap chains
    uint32_t viewCount = 0;
    XRC(xrEnumerateViewConfigurationViews(gInst, gSys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &viewCount, nullptr));
    std::vector<XrViewConfigurationView> vcv(viewCount, XrViewConfigurationView{XR_TYPE_VIEW_CONFIGURATION_VIEW});
    XRC(xrEnumerateViewConfigurationViews(gInst, gSys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, viewCount, &viewCount, vcv.data()));
    if (viewCount != 2) { log("unexpected view count " + std::to_string(viewCount)); return false; }

    uint32_t fmtCount = 0;
    XRC(xrEnumerateSwapchainFormats(gSession, 0, &fmtCount, nullptr));
    std::vector<int64_t> fmts(fmtCount);
    XRC(xrEnumerateSwapchainFormats(gSession, fmtCount, &fmtCount, fmts.data()));
    std::string fl;
    for (auto f : fmts) fl += std::to_string(f) + " ";
    log("swapchain formats: " + fl);
    int64_t pick = 0;
    for (int64_t want : {int64_t(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB), int64_t(DXGI_FORMAT_B8G8R8A8_UNORM_SRGB), int64_t(DXGI_FORMAT_R8G8B8A8_UNORM)})
        for (auto f : fmts) if (f == want && !pick) pick = f;
    if (!pick) { log("no supported swapchain format"); return false; }
    gFmt = static_cast<DXGI_FORMAT>(pick);

    for (int e = 0; e < 2; ++e) {
        XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sc.usageFlags  = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sc.format      = pick;
        sc.sampleCount = 1;
        sc.width       = gW[e] = vcv[e].recommendedImageRectWidth;
        sc.height      = gH[e] = vcv[e].recommendedImageRectHeight;
        sc.faceCount   = 1; sc.arraySize = 1; sc.mipCount = 1;
        XRC(xrCreateSwapchain(gSession, &sc, &gSwap[e]));
        uint32_t n = 0;
        XRC(xrEnumerateSwapchainImages(gSwap[e], 0, &n, nullptr));
        gImages[e].assign(n, XrSwapchainImageD3D12KHR{XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
        XRC(xrEnumerateSwapchainImages(gSwap[e], n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(gImages[e].data())));
        log("eye " + std::to_string(e) + " swapchain " + std::to_string(gW[e]) + "x" + std::to_string(gH[e]) + ", " + std::to_string(n) + " images");
    }

    // --- our own tiny command infrastructure
    if (FAILED(gDev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&gAlloc)))) { log("CreateCommandAllocator failed"); return false; }
    if (FAILED(gDev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, gAlloc, nullptr, IID_PPV_ARGS(&gList)))) { log("CreateCommandList failed"); return false; }
    gList->Close();
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 1;
    if (FAILED(gDev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&gRtv)))) { log("CreateDescriptorHeap failed"); return false; }
    gRtvInc = gDev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if (FAILED(gDev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gFence)))) { log("CreateFence failed"); return false; }
    gFenceEvt = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    return true;
}

void waitGpu(ID3D12CommandQueue* q) {
    UINT64 v = ++gFenceVal;
    q->Signal(gFence, v);
    if (gFence->GetCompletedValue() < v) {
        gFence->SetEventOnCompletion(v, gFenceEvt);
        WaitForSingleObject(gFenceEvt, 1000);
    }
}

// Clears one swap chain image to a colour (images are in RENDER_TARGET state while acquired).
bool clearImage(ID3D12CommandQueue* q, ID3D12Resource* tex, float const* rgba) {
    if (FAILED(gAlloc->Reset())) return false;
    if (FAILED(gList->Reset(gAlloc, nullptr))) return false;
    D3D12_RENDER_TARGET_VIEW_DESC rd{};
    rd.Format = gFmt; rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    D3D12_CPU_DESCRIPTOR_HANDLE h = gRtv->GetCPUDescriptorHandleForHeapStart();
    gDev->CreateRenderTargetView(tex, &rd, h);
    gList->ClearRenderTargetView(h, rgba, 0, nullptr);
    if (FAILED(gList->Close())) return false;
    ID3D12CommandList* l[] = {gList};
    q->ExecuteCommandLists(1, l);
    waitGpu(q); // spike: simple and safe; the real renderer will use a ring of allocators
    return true;
}

void pollEvents() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(gInst, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto const& e = *reinterpret_cast<XrEventDataSessionStateChanged const*>(&ev);
            log("session state -> " + std::to_string(int(e.state)));
            if (e.state == XR_SESSION_STATE_READY && !gSessionRunning) {
                XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (XR_SUCCEEDED(xrBeginSession(gSession, &bi))) { gSessionRunning = true; log("session begun - put the headset on."); }
            } else if (e.state == XR_SESSION_STATE_STOPPING && gSessionRunning) {
                xrEndSession(gSession); gSessionRunning = false;
            } else if (e.state == XR_SESSION_STATE_EXITING || e.state == XR_SESSION_STATE_LOSS_PENDING) {
                log("session ending, VR off until the game restarts");
                destroyXr();
                gStage = Stage::Failed;
                return;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            log("instance loss pending");
            destroyXr(); gStage = Stage::Failed; return;
        }
        ev = XrEventDataBuffer{XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void frame() {
    pollEvents();
    if (gStage != Stage::Running || !gSessionRunning) return;
    ID3D12CommandQueue* q = nullptr;
    { std::lock_guard<std::mutex> lk(gQMx); q = gQueue; }
    if (!q) return;

    XrFrameState fs{XR_TYPE_FRAME_STATE};
    XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
    if (XR_FAILED(xrWaitFrame(gSession, &wi, &fs))) return;
    XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(xrBeginFrame(gSession, &bi))) return;

    XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    bool submit = false;
    if (fs.shouldRender) {
        XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
        li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        li.displayTime           = fs.predictedDisplayTime;
        li.space                 = gSpace;
        XrViewState vs{XR_TYPE_VIEW_STATE};
        XrView      views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        uint32_t    cnt = 0;
        if (XR_SUCCEEDED(xrLocateViews(gSession, &li, &vs, 2, &cnt, views)) && cnt == 2) {
            submit = true;
            for (int e = 0; e < 2; ++e) {
                XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                uint32_t idx = 0;
                if (XR_FAILED(xrAcquireSwapchainImage(gSwap[e], &ai, &idx))) { submit = false; break; }
                XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wait.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(gSwap[e], &wait);
                auto const& o = views[e].pose.orientation;
                float col[4] = {0.15f + 0.85f * std::fabs(o.x), 0.15f + 0.85f * std::fabs(o.y), 0.15f + 0.85f * std::fabs(o.z), 1.f};
                if (e == 1) std::swap(col[0], col[2]); // eyes differ so stereo is visible
                clearImage(q, gImages[e][idx].texture, col);
                XrSwapchainImageReleaseInfo rl{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(gSwap[e], &rl);
                pv[e].pose = views[e].pose;
                pv[e].fov  = views[e].fov;
                pv[e].subImage.swapchain = gSwap[e];
                pv[e].subImage.imageRect = {{0, 0}, {int32_t(gW[e]), int32_t(gH[e])}};
                pv[e].subImage.imageArrayIndex = 0;
            }
            if (gPoseLogs < 6 || gFrames % 900 == 0) {
                ++gPoseLogs;
                auto const& p = views[0].pose;
                log("head(left eye) pos=(" + std::to_string(p.position.x) + "," + std::to_string(p.position.y) + "," + std::to_string(p.position.z)
                    + ") quat=(" + std::to_string(p.orientation.x) + "," + std::to_string(p.orientation.y) + "," + std::to_string(p.orientation.z)
                    + "," + std::to_string(p.orientation.w) + ")");
            }
        }
    }
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    layer.space     = gSpace;
    layer.viewCount = 2;
    layer.views     = pv;
    XrCompositionLayerBaseHeader const* layers[] = {reinterpret_cast<XrCompositionLayerBaseHeader const*>(&layer)};
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime          = fs.predictedDisplayTime;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount           = submit ? 1 : 0;
    ei.layers               = layers;
    xrEndFrame(gSession, &ei);
}

void onPresent() {
    ++gFrames;
    if (gFrames == 1) log("first Present seen - the hook works.");
    if (gFrames == 60 || gFrames == 240) {
        ID3D12CommandQueue* q = nullptr;
        { std::lock_guard<std::mutex> lk(gQMx); q = gQueue; }
        log("frame " + std::to_string(gFrames) + ": direct queue captured=" + (q ? "yes" : "NO") + ", stage=" + std::to_string(int(gStage)));
    }
    if (gStage == Stage::Failed) return;
    if (gStage == Stage::Waiting) {
        if (gFrames < gNextAttempt) return;
        ++gAttempts;
        log("starting OpenXR (attempt " + std::to_string(gAttempts) + ")");
        if (initXr()) { gStage = Stage::Running; log("OpenXR ready, waiting for the runtime to start the session."); }
        else {
            destroyXr();
            if (gAttempts >= 5) { gStage = Stage::Failed; log("giving up: no usable headset/runtime. Start SteamVR/Oculus/Virtual Desktop OpenXR runtime first and restart the game."); }
            else gNextAttempt = gFrames + 1800;
        }
        return;
    }
    frame();
}

HRESULT STDMETHODCALLTYPE presentDetour(IDXGISwapChain* sc, UINT sync, UINT flags) {
    onPresent();
    return gPresentOrig(sc, sync, flags);
}
HRESULT STDMETHODCALLTYPE present1Detour(IDXGISwapChain1* sc, UINT sync, UINT flags, DXGI_PRESENT_PARAMETERS const* p) {
    onPresent();
    return gPresent1Orig(sc, sync, flags, p);
}
void STDMETHODCALLTYPE execDetour(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* l) {
    {
        std::lock_guard<std::mutex> lk(gQMx);
        if (!gDirectQueues.count(q) && !gOtherQueues.count(q)) {
            D3D12_COMMAND_QUEUE_DESC d = q->GetDesc();
            (d.Type == D3D12_COMMAND_LIST_TYPE_DIRECT ? gDirectQueues : gOtherQueues).insert(q);
        }
        if (gDirectQueues.count(q)) gQueue = q;
        static bool seen = false;
        if (!seen) { seen = true; log("first ExecuteCommandLists seen - the hook works."); }
    }
    gExecOrig(q, n, l);
}

} // namespace

bool install(LogFn logFn) {
    gLog = logFn;
    if (gInstalled) return true;
    HWND hw = CreateWindowExA(0, "STATIC", "vrdummy", WS_OVERLAPPED, 0, 0, 100, 100, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    IDXGIFactory4* fac = nullptr; ID3D12Device* dev = nullptr; ID3D12CommandQueue* q = nullptr; IDXGISwapChain1* sc = nullptr;
    bool ok = false;
    do {
        if (!hw) break;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fac)))) break;
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) break;
        D3D12_COMMAND_QUEUE_DESC qd{};
        if (FAILED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q)))) break;
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = 100; sd.Height = 100; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (FAILED(fac->CreateSwapChainForHwnd(q, hw, &sd, nullptr, nullptr, &sc))) break;
        void** sv = *reinterpret_cast<void***>(sc);
        void** qv = *reinterpret_cast<void***>(q);
        gPresentTarget = sv[8]; gPresent1Target = sv[22]; gExecTarget = qv[10];
        ok = true;
    } while (false);
    if (sc) sc->Release();
    if (q) q->Release();
    if (dev) dev->Release();
    if (fac) fac->Release();
    if (hw) DestroyWindow(hw);
    if (!ok) { log("could not read Direct3D 12 vtables, VR disabled."); return false; }
    int r1 = ll::memory::hook(gExecTarget, reinterpret_cast<void*>(&execDetour), reinterpret_cast<void**>(&gExecOrig), ll::memory::HookPriority::Normal);
    int r2 = ll::memory::hook(gPresentTarget, reinterpret_cast<void*>(&presentDetour), reinterpret_cast<void**>(&gPresentOrig), ll::memory::HookPriority::Normal);
    int r3 = ll::memory::hook(gPresent1Target, reinterpret_cast<void*>(&present1Detour), reinterpret_cast<void**>(&gPresent1Orig), ll::memory::HookPriority::Normal);
    log("hooks installed (Execute=" + std::to_string(r1) + ", Present=" + std::to_string(r2) + ", Present1=" + std::to_string(r3) + "). OpenXR starts a few seconds after the game renders.");
    gInstalled = true;
    return true;
}

void uninstall() {
    if (!gInstalled) return;
    gStage = Stage::Failed; // stop using OpenXR before the hooks go away
    destroyXr();
    if (gPresent1Orig) ll::memory::unhook(gPresent1Target, reinterpret_cast<void*>(&present1Detour));
    if (gPresentOrig) ll::memory::unhook(gPresentTarget, reinterpret_cast<void*>(&presentDetour));
    if (gExecOrig) ll::memory::unhook(gExecTarget, reinterpret_cast<void*>(&execDetour));
    gInstalled = false;
}

} // namespace vr::xr
