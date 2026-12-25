#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions), 2026-12-23: FSR 4, the way AMD hands it out.
//
// AMD gives FSR 4 to everybody as a signed DLL for DirectX 12 (FidelityFX SDK 2.4, MIT) and nowhere as source, and Skyrim draws with DirectX 11. So
// each picture goes across: copied into textures both sides know, drawn there by AMD's DLL on a DirectX 12 device of the same card, and back.
// Two fences keep the order on the card itself; the processor waits for nothing.
//
// Which FSR draws is for AMD's DLL and the card's driver to say: FSR 4 on a Radeon that has it, FSR 3.1 on every other card, whoever made it. What() tells.
// Off unless [Upscale] Fsr4=1 and both of AMD's files are in Data\Shaders\Upscaling\FSR4; whenever something fails, the FSR 3.1 that is built in
// goes on drawing. Fsr4=1 is for a Radeon that has FSR 4 and nobody else: every other card, an older Radeon too, would only pay for the way across to get the
// FSR 3.1 it has already (2026-12-25). No game code in here, so local-tools/perf/upscale/dlss-probe/fsr-leaves.cpp runs this very file outside the game.

#include <cstdint>
#include <memory>
#include <string>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D11ShaderResourceView;

namespace DovakarnFsr12
{
	// One picture. Depth comes as a view because the game's (24 bits and a stencil) cannot be shared as it is
	struct Picture
	{
		ID3D11Texture2D* colour = nullptr;
		ID3D11ShaderResourceView* depth = nullptr;
		ID3D11Texture2D* motion = nullptr;
		ID3D11Texture2D* flies = nullptr;  // the reactive mask; may be null
		ID3D11Texture2D* to = nullptr;     // may be the colour itself
		uint32_t width = 0, height = 0;    // what is drawn of it
		float shiftX = 0, shiftY = 0;      // the camera's shift in dots
		float milliseconds = 16.6f;
		float nearest = 15, farthest = 353840, tall = 1.2f;
		float sharpness = 0;
		bool sharpen = false, forget = false;
	};

	constexpr uint32_t kAnyCard = 0, kRadeon = 0x1002;  // the maker's number in PCI, as DXGI tells it

	class Bridge
	{
	public:
		Bridge();
		~Bridge();  // gives nothing back, Release() does: ours goes with the game, when AMD's DLL and the card's may be gone already
		// a_folder: where AMD's two files lie. a_width, a_height: the screen's; a_most...: the most that is ever drawn. False: it cannot be had here, Why() says it
		// a_maker: only on a card of this maker, and only when its FSR is a 4 or later. kAnyCard: whatever AMD's DLL has for whatever card (for tests)
		bool Make(ID3D11Device* a_device, const wchar_t* a_folder, uint32_t a_width, uint32_t a_height, uint32_t a_mostWidth, uint32_t a_mostHeight, bool a_aboveWhite, uint32_t a_maker = kAnyCard);
		bool Draw(ID3D11DeviceContext* a_context, const Picture& a_picture);
		void Release();

		bool Ready() const;
		const std::string& What() const;  // the version that draws: "4.1.2", "3.1.6"
		const std::string& Why() const;   // what went wrong last
		bool NotForThisCard() const;      // Make() said no because of the card itself, and nothing is broken
		const std::string& Offered() const;  // every version AMD's DLL has for this card
		double Milliseconds() const;      // what AMD's own part took on the card, a few pictures ago
		uint64_t Bytes() const;           // the card's memory it takes for itself

	private:
		struct Inside;
		std::unique_ptr<Inside> inside;
	};
}
