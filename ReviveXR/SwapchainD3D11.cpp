#include <d3d11.h>

#include "SwapchainD3D11.h"
#include "Common.h"
#include "Session.h"
#include "Runtime.h"
#include "Log.h"

#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr_platform.h>

ovrTextureSwapChainD3D11::~ovrTextureSwapChainD3D11()
{
	if (StandIn)
		StandIn->Release();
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

	ovrTextureSwapChain chain = new ovrTextureSwapChainD3D11();
	CHK_OVR(chain->Init(session->Session, desc, format));
	CHK_OVR(chain->EnumerateImages<XrSwapchainImageD3D11KHR>(XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR));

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
