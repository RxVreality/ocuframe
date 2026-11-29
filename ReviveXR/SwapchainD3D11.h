#pragma once

#include "Swapchain.h"

struct ID3D11Device;
struct ID3D11Texture2D;

struct ovrTextureSwapChainD3D11 : public ovrTextureSwapChainData
{
public:
	~ovrTextureSwapChainD3D11();

	static ovrResult Create(ovrSession session, ID3D11Device* device, const ovrTextureSwapChainDesc* desc, ovrTextureSwapChain* out_TextureSwapChain);

private:
	// The texture behind a stand-in swapchain, owned here.
	ID3D11Texture2D* StandIn = nullptr;

	static ovrResult CreateStandIn(ID3D11Device* device, const ovrTextureSwapChainDesc* desc, enum DXGI_FORMAT format, ovrTextureSwapChain* out_TextureSwapChain);
};
