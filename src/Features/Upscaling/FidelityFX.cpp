#include "FidelityFX.h"

#include <directx/d3dx12.h>

#include "../../Dovakarn/FsrInputs.h"
#include "../../Dovakarn/MainCamera.h"
#include "../../DovakarnUpscale.h"
#include "../../State.h"
#include "../../Utils/FileSystem.h"
#include "../HDRDisplay.h"
#include "../Upscaling.h"
#include "DX12SwapChain.h"

ffxFunctions ffxModule;

std::vector<std::pair<std::string, std::string>> FidelityFX::dllVersions = {};

void FidelityFX::LoadFFX()
{
	// Load uframe generation DLL and its function pointers
	std::wstring framegenDllName = L"amd_fidelityfx_framegeneration_dx12.dll";
	std::wstring framegenPath = std::wstring(FidelityFX::PluginDir) + L"\\" + framegenDllName;
	featureFSR3FG = LoadLibrary(framegenPath.c_str());

	// Load loader DLL from plugin directory
	std::wstring loaderDllName = L"amd_fidelityfx_loader_dx12.dll";
	std::wstring pluginLoaderPath = std::wstring(FidelityFX::PluginDir) + L"\\" + loaderDllName;

	module = LoadLibrary(pluginLoaderPath.c_str());

	// Cache all DLL versions in the FidelityFX directory
	std::filesystem::path pluginDir = std::filesystem::path(FidelityFX::PluginDir);
	FidelityFX::dllVersions = Util::EnumerateDllVersions(pluginDir);
	for (const auto& [name, versionStr] : FidelityFX::dllVersions)
		logger::info("[FidelityFX] {} version: {}", name, versionStr);

	if (module) {
		logger::info("[FidelityFX] Loader DLL loaded successfully from plugin directory");

		ffxLoadFunctions(&ffxModule, module);

		if (featureFSR3FG) {
			logger::info("[FidelityFX] Frame generation DLL found and available");
		} else {
			logger::warn("[FidelityFX] Frame generation DLL not found - FSR3 frame generation disabled");
		}
	} else {
		logger::error("[FidelityFX] Failed to load {} from plugin directory",
			stl::utf16_to_utf8(loaderDllName).value_or("loader DLL"));
	}
}

void FidelityFX::SetupFrameGeneration()
{
	auto& swapChain = globals::features::upscaling.dx12SwapChain;

	ffx::CreateContextDescFrameGeneration createFg{};
	createFg.displaySize = { swapChain.swapChainDesc.Width, swapChain.swapChainDesc.Height };
	createFg.maxRenderSize = createFg.displaySize;
	createFg.flags = FFX_FRAMEGENERATION_ENABLE_ASYNC_WORKLOAD_SUPPORT;
	createFg.backBufferFormat = ffxApiGetSurfaceFormatDX12(swapChain.swapChainDesc.Format);

	ffx::CreateBackendDX12Desc backendDesc{};
	backendDesc.device = swapChain.d3d12Device.get();

	if (ffx::CreateContext(frameGenContext, nullptr, createFg, backendDesc) != ffx::ReturnCode::Ok)
		logger::critical("[FidelityFX] Failed to create frame generation context!");
}

/**
 * @brief Presents the current frame, optionally performing frame generation using FidelityFX.
 *
 * Configures and dispatches FidelityFX frame generation for the current swap chain frame if enabled. Sets up frame pacing, prepares resources, and issues dispatches for both frame generation parameters and camera information. Increments the internal frame ID after each call.
 *
 * @param a_useFrameGeneration If true, enables frame generation and dispatches the necessary workloads; otherwise, presents without frame generation.
 */
void FidelityFX::Present(bool a_useFrameGeneration, bool a_isHDR)
{
	auto& upscaling = globals::features::upscaling;
	auto& swapChain = globals::features::upscaling.dx12SwapChain;

	// Cache peak nits first since we need HDR feature access
	auto* hdr = globals::features::hdrDisplay.loaded ? &globals::features::hdrDisplay : nullptr;
	float peakNits = hdr ? static_cast<float>(hdr->settings.hdrPeakNits) : 1000.0f;

	// Clamp peak nits to safe range [1.0f, 10000.0f] to prevent invalid values
	peakNits = std::clamp(peakNits, 1.0f, 10000.0f);

	// Detect if HDR parameters changed - if so, we need to reset FG history
	// because frames in the history were encoded with different parameters
	bool hdrParamsChanged = (a_isHDR != prevHDRActive) ||
	                        (a_isHDR && std::abs(peakNits - prevPeakNits) > 1.0f);

	// Update tracking for next frame
	prevHDRActive = a_isHDR;
	prevPeakNits = peakNits;

	// Store HDR state atomically for the callback to access (may be read from async thread)
	// Use seq_cst for both to ensure the callback sees both values consistently
	hdrPeakNits.store(peakNits, std::memory_order_seq_cst);
	isHDRActive.store(a_isHDR, std::memory_order_seq_cst);
	needsReset.store(hdrParamsChanged, std::memory_order_seq_cst);

	ffx::ConfigureDescFrameGeneration configParameters{};

	if (a_useFrameGeneration) {
		configParameters.frameGenerationEnabled = true;

		configParameters.frameGenerationCallback = [](ffxDispatchDescFrameGeneration* params, void* pUserCtx) -> ffxReturnCode_t {
			// Tell FidelityFX the color space so it can properly interpolate. Fixes pixel smearing that occured with HDR on.
			// PQ requires decoding to linear for correct motion interpolation
			// Read atomically with seq_cst since this callback may run on async thread
			bool hdrActive = FidelityFX::isHDRActive.load(std::memory_order_seq_cst);
			if (hdrActive) {
				params->backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_PQ;
				// Set luminance range for PQ decoding (0 to peak nits)
				params->minMaxLuminance[0] = 0.0f;
				params->minMaxLuminance[1] = FidelityFX::hdrPeakNits.load(std::memory_order_seq_cst);
			} else {
				params->backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
			}
			// Force reset when HDR parameters changed to clear internal buffers
			if (FidelityFX::needsReset.exchange(false, std::memory_order_seq_cst)) {
				params->reset = true;
			}
			return ffxModule.Dispatch(reinterpret_cast<ffxContext*>(pUserCtx), &params->header);
		};

		configParameters.frameGenerationCallbackUserContext = &frameGenContext;

	} else {
		configParameters.frameGenerationEnabled = false;

		configParameters.frameGenerationCallbackUserContext = nullptr;
		configParameters.frameGenerationCallback = nullptr;
	}

	configParameters.HUDLessColor = FfxApiResource({});

	configParameters.presentCallback = nullptr;
	configParameters.presentCallbackUserContext = nullptr;

	static uint64_t frameID = 0;

	// If HDR parameters changed, skip a frame ID to force FidelityFX to reset its history
	// This prevents interpolation artifacts when frames were encoded with different parameters
	// Per FidelityFX docs: "Any non-exactly-one difference will reset the frame generation logic"
	if (hdrParamsChanged && a_useFrameGeneration) {
		frameID += 2;  // Skip one ID to trigger reset
	}

	configParameters.frameID = frameID;
	configParameters.swapChain = swapChain.swapChain;
	configParameters.onlyPresentGenerated = false;
	configParameters.flags = 0;
	configParameters.allowAsyncWorkloads = true;

	auto renderSize = float2{ (float)globals::game::graphicsState->screenWidth, (float)globals::game::graphicsState->screenHeight } * upscaling.resolutionScale;

	configParameters.generationRect.left = (swapChain.swapChainDesc.Width - swapChain.swapChainDesc.Width) / 2;
	configParameters.generationRect.top = (swapChain.swapChainDesc.Height - swapChain.swapChainDesc.Height) / 2;
	configParameters.generationRect.width = swapChain.swapChainDesc.Width;
	configParameters.generationRect.height = swapChain.swapChainDesc.Height;

	if (ffx::Configure(frameGenContext, configParameters) != ffx::ReturnCode::Ok) {
		logger::critical("[FidelityFX] Failed to configure frame generation!");
	}

	// Register UI buffer with FidelityFX only when FG is active
	// When paused, UI is composited in HDROutputCS to avoid flickering from inconsistent FidelityFX compositing
	ffx::ConfigureDescFrameGenerationSwapChainRegisterUiResourceDX12 uiConfig{};
	if (a_useFrameGeneration) {
		uiConfig.uiResource = ffxApiGetResourceDX12(swapChain.uiBufferWrapped->resource.get());
		// Use both premultiplied alpha and double buffering for consistent blending
		uiConfig.flags = FFX_FRAMEGENERATION_UI_COMPOSITION_FLAG_USE_PREMUL_ALPHA |
		                 FFX_FRAMEGENERATION_UI_COMPOSITION_FLAG_ENABLE_INTERNAL_UI_DOUBLE_BUFFERING;
	} else {
		// No UI resource when FG is disabled - backbuffer already has UI composited
		uiConfig.uiResource = FfxApiResource({});
		uiConfig.flags = 0;
	}

	if (ffx::Configure(swapChainContext, uiConfig) != ffx::ReturnCode::Ok) {
		logger::critical("[FidelityFX] Failed to configure UI composition!");
	}

	if (a_useFrameGeneration) {
		ffx::DispatchDescFrameGenerationPrepare dispatchParameters{};

		dispatchParameters.commandList = swapChain.commandLists[swapChain.frameIndex].get();

		dispatchParameters.motionVectorScale.x = renderSize.x;
		dispatchParameters.motionVectorScale.y = renderSize.y;
		dispatchParameters.renderSize.width = static_cast<uint32_t>(renderSize.x);
		dispatchParameters.renderSize.height = static_cast<uint32_t>(renderSize.y);

		dispatchParameters.jitterOffset.x = -upscaling.jitter.x;
		dispatchParameters.jitterOffset.y = -upscaling.jitter.y;

		dispatchParameters.frameTimeDelta = RE::GetSecondsSinceLastFrame() * 1000.f;

		dispatchParameters.cameraFar = *globals::game::cameraFar;
		dispatchParameters.cameraNear = *globals::game::cameraNear;

		dispatchParameters.cameraFovAngleVertical = Util::GetVerticalFOVRad();
		dispatchParameters.viewSpaceToMetersFactor = 0.01428222656f;

		dispatchParameters.frameID = frameID;

		dispatchParameters.depth = ffxApiGetResourceDX12(swapChain.depthBufferShared12->resource.get());
		dispatchParameters.motionVectors = ffxApiGetResourceDX12(swapChain.motionVectorBufferShared12->resource.get());

		ffx::DispatchDescFrameGenerationPrepareCameraInfo cameraConfig{};

		// Dovakarn: the main camera, never the last one the game drew something with (Dovakarn/MainCamera.h)
		const auto& camera = DovakarnCamera::Now();
		for (int i = 0; i < 3; ++i) {
			cameraConfig.cameraRight[i] = camera.right[i];
			cameraConfig.cameraUp[i] = camera.up[i];
			cameraConfig.cameraForward[i] = camera.ahead[i];
			cameraConfig.cameraPosition[i] = camera.at[i];
		}

		if (ffx::Dispatch(frameGenContext, dispatchParameters, cameraConfig) != ffx::ReturnCode::Ok) {
			logger::critical("[FidelityFX] Failed to dispatch frame generation!");
		}
	}

	frameID++;

	// Set isFrameGenActive based on whether FSR3 frame generation is enabled
	isFrameGenActive = a_useFrameGeneration;
}

bool FidelityFX::Stale() const
{
	return fsrScratchBuffer && (madeForDx12 != DovakarnUpscale::settings.fsr4 ||
								   madeForHdr != (globals::features::hdrDisplay.loaded || DovakarnUpscale::settings.fsrHdr));
}

void FidelityFX::CreateFSRResources()
{
	// Prevent multiple allocations
	if (fsrScratchBuffer) {
		logger::warn("[FidelityFX] FSR resources already created, skipping allocation");
		return;
	}

	auto fsrDevice = ffxGetDeviceDX11_Fsr31(globals::d3d::device);

	uint32_t numContexts = 1;
	size_t scratchBufferSize = ffxGetScratchMemorySizeDX11(numContexts);
	fsrScratchBuffer = calloc(scratchBufferSize, 1);
	if (!fsrScratchBuffer) {
		logger::critical("[FidelityFX] Failed to allocate FSR3 scratch buffer memory!");
		return;
	}
	memset(fsrScratchBuffer, 0, scratchBufferSize);

	FfxInterface fsrInterface;
	if (ffxGetInterfaceDX11(&fsrInterface, fsrDevice, fsrScratchBuffer, scratchBufferSize, numContexts) != FFX_OK) {
		logger::critical("[FidelityFX] Failed to initialize FSR3 backend interface!");
		free(fsrScratchBuffer);
		fsrScratchBuffer = nullptr;
		return;
	}

	float2 screenSize{ (float)globals::game::graphicsState->screenWidth, (float)globals::game::graphicsState->screenHeight };
	auto renderSize = Util::ConvertToDynamic(screenSize);

	uint32_t displayWidth = (uint32_t)screenSize.x;
	uint32_t displayHeight = (uint32_t)screenSize.y;
	uint32_t renderWidth = (uint32_t)renderSize.x;
	uint32_t renderHeight = (uint32_t)renderSize.y;

	// Dovakarn: dynamic resolution (or the A/B test switch) may raise the render size up to the screen's at run time, and
	// FSR refuses a render size above the one its context was made for
	if (DovakarnUpscale::SizeForDynamic() || DovakarnUpscaleOverride != -1) {
		renderWidth = displayWidth;
		renderHeight = displayHeight;
	}

	FfxFsr3ContextDescription contextDescription;
	contextDescription.maxRenderSize.width = renderWidth;
	contextDescription.maxRenderSize.height = renderHeight;
	contextDescription.maxUpscaleSize.width = displayWidth;
	contextDescription.maxUpscaleSize.height = displayHeight;
	contextDescription.displaySize.width = displayWidth;
	contextDescription.displaySize.height = displayHeight;
	contextDescription.flags = FFX_FSR3_ENABLE_UPSCALING_ONLY | FFX_FSR3_ENABLE_AUTO_EXPOSURE;
	// Dovakarn: what FSR gets is the picture before the game's own tone, on every screen: it goes above white (upstream #3076). Without the word
	// for it a bright sky eats the leaves before it
	madeForHdr = globals::features::hdrDisplay.loaded || DovakarnUpscale::settings.fsrHdr;
	if (madeForHdr)
		contextDescription.flags |= FFX_FSR3_ENABLE_HIGH_DYNAMIC_RANGE;
	if (globals::features::hdrDisplay.loaded) {
		contextDescription.backBufferFormat = FFX_SURFACE_FORMAT_R10G10B10A2_UNORM;
	} else {
		contextDescription.backBufferFormat = FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
	}
	contextDescription.backendInterfaceUpscaling = fsrInterface;

	if (ffxFsr3ContextCreate(&fsrContext[0], &contextDescription) != FFX_OK) {
		logger::critical("[FidelityFX] Failed to initialize FSR3 context!");
		free(fsrScratchBuffer);
		fsrScratchBuffer = nullptr;
		return;
	}
	logger::info("[FidelityFX] Created FSR3 context (Display: {}x{}, Render: {}x{}, above white: {})",
		displayWidth, displayHeight, renderWidth, renderHeight, madeForHdr ? "yes" : "no");

	// Dovakarn: beside it, so that there is always one that can draw
	madeForDx12 = DovakarnUpscale::settings.fsr4;
	if (madeForDx12) {
		if (dx12.Make(globals::d3d::device, L"Data\\Shaders\\Upscaling\\FSR4", displayWidth, displayHeight, renderWidth, renderHeight, madeForHdr, madeForDx12 == 1 ? DovakarnFsr12::kRadeon : DovakarnFsr12::kAnyCard))
			logger::info("[Dovakarn] Upscale: AMD's own DLL draws, with FSR {} (for this card it has {}), {} MB of the card's memory", dx12.What(), dx12.Offered(), dx12.Bytes() >> 20);
		else if (dx12.NotForThisCard())
			logger::info("[Dovakarn] Upscale: {}: the FSR that is built in draws", dx12.Why());
		else
			logger::warn("[Dovakarn] Upscale: Fsr4={}, but AMD's own DLL cannot draw here ({}): the FSR that is built in does", madeForDx12, dx12.Why());
	}
}

void FidelityFX::DestroyFSRResources()
{
	dx12.Release();
	dx12Drawn = 0;

	if (ffxFsr3ContextDestroy(&fsrContext[0]) != FFX_OK)
		logger::critical("[FidelityFX] Failed to destroy FSR3 context!");

	// Free the scratch buffer to prevent memory leak
	if (fsrScratchBuffer) {
		free(fsrScratchBuffer);
		fsrScratchBuffer = nullptr;
	}

	// Reset crash logging flag when resources are destroyed
	fsrDispatchCrashLogged = false;
}

FfxResource ffxGetResource(ID3D11Resource* dx11Resource,
	[[maybe_unused]] wchar_t const* ffxResName,
	FfxResourceStates state = FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ)
{
	FfxResource resource = {};
	resource.resource = reinterpret_cast<void*>(const_cast<ID3D11Resource*>(dx11Resource));
	resource.state = state;
	resource.description = GetFfxResourceDescriptionDX11(dx11Resource);

#ifdef _DEBUG
	if (ffxResName) {
		wcscpy_s(resource.name, ffxResName);
	}
#endif

	return resource;
}

bool FidelityFX::UpscaleByDx12(const FfxFsr3DispatchUpscaleDescription& a_picture, ID3D11ShaderResourceView* a_depth)
{
	if (!dx12.Ready())
		return false;
	const auto texture = [](const FfxResource& a_resource) { return static_cast<ID3D11Texture2D*>(static_cast<ID3D11Resource*>(a_resource.resource)); };
	DovakarnFsr12::Picture picture;
	picture.colour = texture(a_picture.color);
	picture.depth = a_depth;
	picture.motion = texture(a_picture.motionVectors);
	picture.flies = texture(a_picture.reactive);
	picture.to = texture(a_picture.upscaleOutput);
	picture.width = a_picture.renderSize.width;
	picture.height = a_picture.renderSize.height;
	picture.shiftX = a_picture.jitterOffset.x;
	picture.shiftY = a_picture.jitterOffset.y;
	picture.milliseconds = a_picture.frameTimeDelta;
	picture.nearest = a_picture.cameraNear;
	picture.farthest = a_picture.cameraFar;
	picture.tall = a_picture.cameraFovAngleVertical;
	picture.sharpen = a_picture.enableSharpening;
	picture.sharpness = a_picture.sharpness;
	picture.forget = a_picture.reset;
	if (!dx12.Draw(globals::d3d::context, picture)) {
		if (!dx12.Ready())
			logger::error("[Dovakarn] Upscale: AMD's own DLL stopped drawing ({}): the FSR that is built in goes on", dx12.Why());
		return false;
	}
	if (++dx12Drawn == 600)
		logger::info("[Dovakarn] Upscale: 600 pictures by FSR {}; AMD's part of one takes the card {:.2f} ms", dx12.What(), dx12.Milliseconds());
	return true;
}

bool FidelityFX::Upscale(ID3D11Resource* a_upscalingTexture, ID3D11Resource* a_reactiveMask, ID3D11Resource* a_transparencyCompositionMask, ID3D11Resource* a_motionVectors, float a_sharpness, ID3D11Resource* a_unsharpened)
{
	auto renderer = globals::game::renderer;
	auto context = globals::d3d::context;
	auto state = globals::state;
	auto& depthTexture = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];

	float2 screenSize{ (float)globals::game::graphicsState->screenWidth, (float)globals::game::graphicsState->screenHeight };
	auto renderSize = Util::ConvertToDynamic(screenSize);

	auto& upscaling = globals::features::upscaling;
	auto jitter = upscaling.jitter;

	if (state->frameAnnotations)
		state->BeginPerfEvent("FSR Dispatch");

	FfxFsr3DispatchUpscaleDescription dispatchParameters{};
	dispatchParameters.commandList = ffxGetCommandListDX11(context);
	dispatchParameters.color = ffxGetResource(a_upscalingTexture, L"FSR3_Input_OutputColor");
	dispatchParameters.depth = ffxGetResource(depthTexture.texture, L"FSR3_InputDepth");
	dispatchParameters.motionVectors = ffxGetResource(a_motionVectors, L"FSR3_InputMotionVectors");
	dispatchParameters.exposure = ffxGetResource(nullptr, L"FSR3_InputExposure");
	// Without its sharpening FSR writes while it still reads the picture: that needs a texture of its own
	dispatchParameters.upscaleOutput = ffxGetResource(a_unsharpened ? a_unsharpened : a_upscalingTexture, L"FSR3_OutputColor");
	dispatchParameters.reactive = ffxGetResource(a_reactiveMask, L"FSR3_InputReactiveMap");
	dispatchParameters.transparencyAndComposition = ffxGetResource(a_transparencyCompositionMask, L"FSR3_TransparencyAndCompositionMap");

	dispatchParameters.motionVectorScale.x = renderSize.x;
	dispatchParameters.motionVectorScale.y = renderSize.y;
	dispatchParameters.renderSize.width = (uint)renderSize.x;
	dispatchParameters.renderSize.height = (uint)renderSize.y;

	dispatchParameters.jitterOffset.x = -jitter.x;
	dispatchParameters.jitterOffset.y = -jitter.y;

	dispatchParameters.frameTimeDelta = *globals::game::deltaTime * 1000.f;
	dispatchParameters.cameraFar = *globals::game::cameraFar;
	dispatchParameters.cameraNear = *globals::game::cameraNear;
	dispatchParameters.enableSharpening = !a_unsharpened;
	dispatchParameters.sharpness = a_sharpness;
	dispatchParameters.cameraFovAngleVertical = Util::GetVerticalFOVRad();
	// Dovakarn: the main camera's own, never what the last camera left in the engine's globals (Dovakarn/FsrInputs.h)
	if (const auto& camera = DovakarnCamera::Now(); DovakarnUpscale::settings.fsrLens && camera.known)
		if (const auto lens = DovakarnFsr::LensOf(camera.lens); lens.known) {
			static bool said = false;
			if (!said && std::abs(lens.nearest - dispatchParameters.cameraNear) > 0.02f * lens.nearest) {
				said = true;
				logger::info("[Dovakarn] Upscale: the world is drawn from {:.1f} to {:.0f} units, and the engine's globals said {:.1f} to {:.0f}: FSR gets the first", lens.nearest, lens.farthest,
					dispatchParameters.cameraNear, dispatchParameters.cameraFar);
			}
			dispatchParameters.cameraNear = lens.nearest;
			dispatchParameters.cameraFar = lens.farthest;
			dispatchParameters.cameraFovAngleVertical = lens.tall;
		}
	dispatchParameters.viewSpaceToMetersFactor = 0.01428222656f;
	dispatchParameters.reset = upscaling.resetHistory;
	dispatchParameters.preExposure = 1.0f;
	dispatchParameters.flags = 0;

	if (UpscaleByDx12(dispatchParameters, depthTexture.depthSRV)) {
		DovakarnUpscale::Told(dispatchParameters.reset, upscaling.history);
		if (state->frameAnnotations)
			state->EndPerfEvent();
		return true;
	}
	if (dx12Drawn) {  // the one that is built in has not seen the pictures before
		dispatchParameters.reset = true;
		dx12Drawn = 0;
	}

	bool done = false;
	__try {
		done = ffxFsr3ContextDispatchUpscale(&fsrContext[0], &dispatchParameters) == FFX_OK;
		if (!done)
			logger::critical("[FidelityFX] Failed to dispatch upscaling!");
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		if (!fsrDispatchCrashLogged) {
			logger::critical("[FidelityFX] FSR3 dispatch crashed - this may be caused by RenderDoc capture interfering with FSR operations. Try disabling RenderDoc capture.");
			fsrDispatchCrashLogged = true;
		}
	}
	if (done)
		DovakarnUpscale::Told(dispatchParameters.reset, upscaling.history);
	else
		globals::features::upscaling.history.Missed();

	if (state->frameAnnotations)
		state->EndPerfEvent();
	return done;
}