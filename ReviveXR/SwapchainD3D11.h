#pragma once

#include "Swapchain.h"

struct ID3D11Device;
struct ID3D11Texture2D;
struct D3D11FormatConverter;

struct ovrTextureSwapChainD3D11 : public ovrTextureSwapChainData
{
public:
	~ovrTextureSwapChainD3D11();

	virtual ovrResult Commit(ovrSession session) override;

	static ovrResult Create(ovrSession session, ID3D11Device* device, const ovrTextureSwapChainDesc* desc, ovrTextureSwapChain* out_TextureSwapChain);

private:
	// The texture behind a stand-in swapchain, owned here.
	ID3D11Texture2D* StandIn = nullptr;

	// For a format the runtime doesn't offer (R11G11B10F): the game draws into textures in the format it
	// asked for, and each commit converts the image into the runtime's format.
	D3D11FormatConverter* Converter = nullptr;

	static ovrResult CreateStandIn(ID3D11Device* device, const ovrTextureSwapChainDesc* desc, enum DXGI_FORMAT format, ovrTextureSwapChain* out_TextureSwapChain);
};
