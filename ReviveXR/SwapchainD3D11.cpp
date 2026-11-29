#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
#include <cstring>
#include <vector>

#include "SwapchainD3D11.h"
#include "Common.h"
#include "Session.h"
#include "Runtime.h"
#include "Log.h"

#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr_platform.h>

using Microsoft::WRL::ComPtr;

// Converts a game's image in a format the runtime doesn't offer into the runtime's swapchain image by
// drawing it with a small shader. A plain copy can't change formats: D3D11 copies between R11G11B10F
// and RGBA16F do nothing, which is one way Stormland could reach the headset black. The draw runs in a
// separate device context state, so none of the game's pipeline state is touched.
struct D3D11FormatConverter
{
	ComPtr<ID3D11Device> Device;
	ComPtr<ID3D11DeviceContext1> Context;
	ComPtr<ID3DDeviceContextState> State;
	ComPtr<ID3D11VertexShader> VertexShader;
	ComPtr<ID3D11PixelShader> PixelShader;
	std::vector<ComPtr<ID3D11Texture2D>> GameImages;
	std::vector<ComPtr<ID3D11Texture2D>> RuntimeImages;
	std::vector<ComPtr<ID3D11ShaderResourceView>> Sources;
	std::vector<ComPtr<ID3D11RenderTargetView>> Targets;
	UINT Width = 0, Height = 0;
	uint64_t Commits = 0;
	int Samples = 0;

	static HRESULT Compile(const char* source, const char* target, ComPtr<ID3DBlob>& blob)
	{
		static pD3DCompile compile = nullptr;
		if (!compile)
		{
			HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
			if (module)
				compile = (pD3DCompile)GetProcAddress(module, "D3DCompile");
		}
		if (!compile)
			return E_NOINTERFACE;
		ComPtr<ID3DBlob> errors;
		HRESULT hr = compile(source, strlen(source), nullptr, nullptr, nullptr, "main", target, 0, 0, &blob, &errors);
		if (FAILED(hr) && errors)
			RevLog("Shader compile failed: %s", (const char*)errors->GetBufferPointer());
		return hr;
	}

	HRESULT Init(ID3D11Device* device, const ovrTextureSwapChainDesc* desc, DXGI_FORMAT gameFormat, DXGI_FORMAT runtimeFormat,
		const std::vector<ID3D11Texture2D*>& runtimeImages)
	{
		Device = device;
		Width = desc->Width;
		Height = desc->Height;

		ComPtr<ID3D11DeviceContext> context;
		device->GetImmediateContext(&context);
		HRESULT hr = context.As(&Context);
		ComPtr<ID3D11Device1> device1;
		if (SUCCEEDED(hr))
			hr = device->QueryInterface(IID_PPV_ARGS(&device1));
		if (FAILED(hr))
			return hr;

		D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
		UINT flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
		hr = device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &State);
		if (FAILED(hr))
			return hr;

		static const char* vs =
			"float4 main(uint id : SV_VertexID) : SV_Position {"
			"  float2 uv = float2((id << 1) & 2, id & 2);"
			"  return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }";
		static const char* ps =
			"Texture2D<float4> image : register(t0);"
			"float4 main(float4 position : SV_Position) : SV_Target {"
			"  return float4(image.Load(int3(position.xy, 0)).rgb, 1); }";
		ComPtr<ID3DBlob> vsBlob, psBlob;
		if (FAILED(hr = Compile(vs, "vs_4_0", vsBlob)) || FAILED(hr = Compile(ps, "ps_4_0", psBlob)))
			return hr;
		if (FAILED(hr = device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &VertexShader)))
			return hr;
		if (FAILED(hr = device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &PixelShader)))
			return hr;

		D3D11_TEXTURE2D_DESC texDesc = {};
		texDesc.Width = Width;
		texDesc.Height = Height;
		texDesc.MipLevels = 1;
		texDesc.ArraySize = 1;
		texDesc.Format = gameFormat;
		texDesc.SampleDesc.Count = 1;
		texDesc.Usage = D3D11_USAGE_DEFAULT;
		texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		if (desc->BindFlags & ovrTextureBind_DX_RenderTarget)
			texDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
		if (desc->BindFlags & ovrTextureBind_DX_UnorderedAccess)
			texDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

		for (ID3D11Texture2D* runtimeImage : runtimeImages)
		{
			ComPtr<ID3D11Texture2D> gameImage;
			ComPtr<ID3D11ShaderResourceView> source;
			ComPtr<ID3D11RenderTargetView> target;
			if (FAILED(hr = device->CreateTexture2D(&texDesc, nullptr, &gameImage)))
				return hr;
			CD3D11_SHADER_RESOURCE_VIEW_DESC srv(D3D11_SRV_DIMENSION_TEXTURE2D, gameFormat);
			if (FAILED(hr = device->CreateShaderResourceView(gameImage.Get(), &srv, &source)))
				return hr;
			CD3D11_RENDER_TARGET_VIEW_DESC rtv(D3D11_RTV_DIMENSION_TEXTURE2D, runtimeFormat);
			if (FAILED(hr = device->CreateRenderTargetView(runtimeImage, &rtv, &target)))
				return hr;
			GameImages.push_back(gameImage);
			RuntimeImages.push_back(runtimeImage);
			Sources.push_back(source);
			Targets.push_back(target);
		}
		return S_OK;
	}

	void Convert(uint32_t index)
	{
		if (index >= Targets.size())
			return;

		ComPtr<ID3DDeviceContextState> previous;
		Context->SwapDeviceContextState(State.Get(), &previous);
		D3D11_VIEWPORT viewport = { 0.0f, 0.0f, (float)Width, (float)Height, 0.0f, 1.0f };
		Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		Context->VSSetShader(VertexShader.Get(), nullptr, 0);
		Context->PSSetShader(PixelShader.Get(), nullptr, 0);
		Context->PSSetShaderResources(0, 1, Sources[index].GetAddressOf());
		Context->OMSetRenderTargets(1, Targets[index].GetAddressOf(), nullptr);
		Context->RSSetViewports(1, &viewport);
		Context->Draw(3, 0);
		ID3D11ShaderResourceView* noSource = nullptr;
		Context->PSSetShaderResources(0, 1, &noSource);
		Context->OMSetRenderTargets(0, nullptr, nullptr);
		Context->SwapDeviceContextState(previous.Get(), nullptr);

		// For the first 20 seconds or so, log what the game drew and what the runtime gets at the middle of
		// the left eye every 5 seconds, so a black headset can be told apart from a black image. Reading
		// a pixel back makes the GPU catch up, so it stops after that.
		if (Commits++ % 450 == 0 && Samples++ < 4)
			LogSample(index);
	}

	static float Half(uint16_t h)
	{
		int e = (h >> 10) & 0x1F, m = h & 0x3FF;
		float v = e == 0 ? m / 1024.0f * powf(2, -14) : e == 31 ? INFINITY : (1 + m / 1024.0f) * powf(2, (float)e - 15);
		return (h & 0x8000) ? -v : v;
	}

	static float SmallFloat(uint32_t bits, int mantissaBits)
	{
		int m = bits & ((1 << mantissaBits) - 1), e = (bits >> mantissaBits) & 0x1F;
		float scale = (float)(1 << mantissaBits);
		return e == 0 ? m / scale * powf(2, -14) : e == 31 ? INFINITY : (1 + m / scale) * powf(2, (float)e - 15);
	}

	bool ReadPixel(ID3D11Texture2D* texture, UINT x, UINT y, float rgb[3])
	{
		D3D11_TEXTURE2D_DESC desc;
		texture->GetDesc(&desc);
		D3D11_TEXTURE2D_DESC stagingDesc = {};
		stagingDesc.Width = 1;
		stagingDesc.Height = 1;
		stagingDesc.MipLevels = 1;
		stagingDesc.ArraySize = 1;
		stagingDesc.Format = desc.Format;
		stagingDesc.SampleDesc.Count = 1;
		stagingDesc.Usage = D3D11_USAGE_STAGING;
		stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Texture2D> staging;
		if (FAILED(Device->CreateTexture2D(&stagingDesc, nullptr, &staging)))
			return false;
		D3D11_BOX box = { x, y, 0, x + 1, y + 1, 1 };
		Context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture, 0, &box);
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (FAILED(Context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
			return false;
		bool ok = true;
		if (desc.Format == DXGI_FORMAT_R11G11B10_FLOAT)
		{
			uint32_t p = *(uint32_t*)mapped.pData;
			rgb[0] = SmallFloat(p & 0x7FF, 6);
			rgb[1] = SmallFloat((p >> 11) & 0x7FF, 6);
			rgb[2] = SmallFloat((p >> 22) & 0x3FF, 5);
		}
		else if (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || desc.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS)
		{
			uint16_t* p = (uint16_t*)mapped.pData;
			for (int i = 0; i < 3; i++)
				rgb[i] = Half(p[i]);
		}
		else
		{
			ok = false;
		}
		Context->Unmap(staging.Get(), 0);
		return ok;
	}

	void LogSample(uint32_t index)
	{
		float game[3] = {}, runtime[3] = {};
		UINT x = Width / 4, y = Height / 2;
		bool gameOk = ReadPixel(GameImages[index].Get(), x, y, game);
		bool runtimeOk = ReadPixel(RuntimeImages[index].Get(), x, y, runtime);
		RevLog("Commit %llu: game drew rgb(%.3f %.3f %.3f)%s, runtime gets rgb(%.3f %.3f %.3f)%s at %u,%u",
			Commits, game[0], game[1], game[2], gameOk ? "" : " (unread)", runtime[0], runtime[1], runtime[2],
			runtimeOk ? "" : " (unread)", x, y);
	}
};

ovrTextureSwapChainD3D11::~ovrTextureSwapChainD3D11()
{
	if (StandIn)
		StandIn->Release();
	delete Converter;
}

ovrResult ovrTextureSwapChainD3D11::Commit(ovrSession session)
{
	if (Converter)
		Converter->Convert(CurrentIndex);
	return ovrTextureSwapChainData::Commit(session);
}

// The typeless format a fully typed one belongs to, for games that ask for typeless textures.
static DXGI_FORMAT TypelessFormat(DXGI_FORMAT format)
{
	switch (format)
	{
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:  return DXGI_FORMAT_R8G8B8A8_TYPELESS;
	case DXGI_FORMAT_B8G8R8A8_UNORM:
	case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:  return DXGI_FORMAT_B8G8R8A8_TYPELESS;
	case DXGI_FORMAT_B8G8R8X8_UNORM:
	case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:  return DXGI_FORMAT_B8G8R8X8_TYPELESS;
	case DXGI_FORMAT_R16G16B16A16_FLOAT:   return DXGI_FORMAT_R16G16B16A16_TYPELESS;
	case DXGI_FORMAT_BC1_UNORM:            return DXGI_FORMAT_BC1_TYPELESS;
	case DXGI_FORMAT_BC2_UNORM:            return DXGI_FORMAT_BC2_TYPELESS;
	case DXGI_FORMAT_BC3_UNORM:            return DXGI_FORMAT_BC3_TYPELESS;
	case DXGI_FORMAT_BC6H_UF16:
	case DXGI_FORMAT_BC6H_SF16:            return DXGI_FORMAT_BC6H_TYPELESS;
	case DXGI_FORMAT_BC7_UNORM:            return DXGI_FORMAT_BC7_TYPELESS;
	default:                               return format;
	}
}

// SteamVR can't make cube map swapchains ("Unsupported number of faces: 6") and has no cube layers,
// so a game that asks for one (Stormland, for its loading backdrop) gets a plain D3D11 cube texture
// to draw into instead. Cube layers are already left out when the runtime has no cube support, so
// the game keeps running without that backdrop rather than quitting.
ovrResult ovrTextureSwapChainD3D11::CreateStandIn(ID3D11Device* device, const ovrTextureSwapChainDesc* desc, DXGI_FORMAT format, ovrTextureSwapChain* out_TextureSwapChain)
{
	D3D11_TEXTURE2D_DESC texDesc = {};
	texDesc.Width = desc->Width;
	texDesc.Height = desc->Height;
	texDesc.MipLevels = desc->MipLevels;
	texDesc.ArraySize = desc->ArraySize;
	texDesc.Format = (desc->MiscFlags & ovrTextureMisc_DX_Typeless) ? TypelessFormat(format) : format;
	texDesc.SampleDesc.Count = desc->SampleCount > 0 ? desc->SampleCount : 1;
	texDesc.Usage = D3D11_USAGE_DEFAULT;
	texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	if (desc->BindFlags & ovrTextureBind_DX_RenderTarget)
		texDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
	if (desc->BindFlags & ovrTextureBind_DX_UnorderedAccess)
		texDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
	if (desc->BindFlags & ovrTextureBind_DX_DepthStencil)
		texDesc.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
	texDesc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
	if (desc->MiscFlags & ovrTextureMisc_AllowGenerateMips)
		texDesc.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;

	ovrTextureSwapChainD3D11* chain = new ovrTextureSwapChainD3D11();
	chain->Desc = *desc;
	HRESULT hr = device->CreateTexture2D(&texDesc, nullptr, &chain->StandIn);
	RevLog("Cube map swapchain %ux%u, format %d, %d mips, bind 0x%x, misc 0x%x: runtime has no cube support, "
		"using a stand-in the runtime won't show (hr 0x%08x)", desc->Width, desc->Height, (int)texDesc.Format,
		desc->MipLevels, desc->BindFlags, desc->MiscFlags, (unsigned)hr);
	if (FAILED(hr))
	{
		delete chain;
		return ovrError_RuntimeException;
	}

	XrSwapchainImageD3D11KHR* images = new XrSwapchainImageD3D11KHR[1]();
	images[0].type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
	images[0].texture = chain->StandIn;
	chain->Images = (XrSwapchainImageBaseHeader*)images;
	chain->Length = 1;
	chain->CurrentIndex = 0;

	*out_TextureSwapChain = chain;
	return ovrSuccess;
}

ovrResult ovrTextureSwapChainD3D11::Create(ovrSession session, ID3D11Device* device, const ovrTextureSwapChainDesc* desc, ovrTextureSwapChain* out_TextureSwapChain)
{
	// Do some format compatibility conversions before creating the swapchain
	DXGI_FORMAT requested = TextureFormatToDXGIFormat(desc->Format);
	DXGI_FORMAT format = NegotiateFormat(session, requested);
	assert(session->SupportsFormat(format));
	RevLog("Swapchain %s %ux%u, array %d, %d mips, %d samples, format %d -> %d, bind 0x%x, misc 0x%x%s",
		desc->Type == ovrTexture_Cube ? "cube" : "2D", desc->Width, desc->Height, desc->ArraySize, desc->MipLevels,
		desc->SampleCount, (int)requested, (int)format, desc->BindFlags, desc->MiscFlags, desc->StaticImage ? ", static" : "");

	if (desc->Type == ovrTexture_Cube && !Runtime::Get().CompositionCube)
		return CreateStandIn(device, desc, format, out_TextureSwapChain);

	ovrTextureSwapChainD3D11* chain = new ovrTextureSwapChainD3D11();
	CHK_OVR(chain->Init(session->Session, desc, format));
	CHK_OVR(chain->EnumerateImages<XrSwapchainImageD3D11KHR>(XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR));

	// A float format the runtime doesn't offer gets textures in that format for the game, converted on
	// each commit (see D3D11FormatConverter). Other swapped formats keep the view hooks below.
	bool convertible = (requested == DXGI_FORMAT_R11G11B10_FLOAT || requested == DXGI_FORMAT_R16G16B16A16_FLOAT) &&
		format != requested && desc->Type == ovrTexture_2D && desc->ArraySize == 1 && desc->MipLevels == 1 &&
		desc->SampleCount <= 1 && !desc->StaticImage;
	if (convertible)
	{
		XrSwapchainImageD3D11KHR* images = (XrSwapchainImageD3D11KHR*)chain->Images;
		std::vector<ID3D11Texture2D*> runtimeImages;
		for (uint32_t i = 0; i < chain->Length; i++)
			runtimeImages.push_back(images[i].texture);

		D3D11FormatConverter* converter = new D3D11FormatConverter();
		HRESULT hr = converter->Init(device, desc, requested, format, runtimeImages);
		RevLog("Converting %ux%u from format %d to %d on each commit: hr 0x%08x", desc->Width, desc->Height,
			(int)requested, (int)format, (unsigned)hr);
		if (SUCCEEDED(hr))
		{
			for (uint32_t i = 0; i < chain->Length; i++)
				images[i].texture = converter->GameImages[i].Get();
			chain->Converter = converter;
			*out_TextureSwapChain = chain;
			return ovrSuccess;
		}
		delete converter;
	}

	// If the app doesn't expect a typeless texture we need to attach the fully qualified format to each texture.
	// A typeless texture whose format was swapped for one the runtime offers (R11G11B10F to RGBA16F) needs
	// it too: the app's views name the format it asked for, which the swapped texture can't take, so the
	// view hooks put the swapped format in their place.
	// Depth formats are always considered typeless in the Oculus SDK, so no need to hook those.
	if ((!(desc->MiscFlags & ovrTextureMisc_DX_Typeless) || format != requested) && !IsDepthFormat(desc->Format))
	{
		// Create the SRVs and RTVs with the real format that the application expects
		CD3D11_SHADER_RESOURCE_VIEW_DESC srv(DescToViewDimension(&chain->Desc), format);
		CD3D11_RENDER_TARGET_VIEW_DESC rtv((D3D11_RTV_DIMENSION)DescToViewDimension(&chain->Desc), format);

		for (uint32_t i = 0; i < chain->Length; i++)
		{
			XrSwapchainImageD3D11KHR image = ((XrSwapchainImageD3D11KHR*)chain->Images)[i];

			HRESULT hr = image.texture->SetPrivateData(RXR_SRV_DESC, sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC), &srv);
			if (SUCCEEDED(hr))
				hr = image.texture->SetPrivateData(RXR_RTV_DESC, sizeof(D3D11_RENDER_TARGET_VIEW_DESC), &rtv);
			if (FAILED(hr))
				return ovrError_RuntimeException;
		}
	}

	*out_TextureSwapChain = chain;
	return ovrSuccess;
}
