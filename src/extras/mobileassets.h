#pragma once

// Support for the Android (mobile) version of the GTA III assets.
//
// The mobile models/gta3_unc.img keeps its textures in a mobile-specific RenderWare
// format (platform id 12, 16 bit, BGR565 / BGRA4444) that librw can't read.
// Everything else (DFF, COL, IDE/IPL, ...) is already in the PC format.
//
// PrepareModelsImg() converts models/gta3_unc.img + gta3_unc.dir into a PC style
// models/gta3.img + gta3.dir (D3D8 textures, 32 bit) the first time the game is started.

#include <stdint.h>
#include <stddef.h>
#include <vector>

namespace MobileAssets
{
	// Converts one mobile TXD into a PC (D3D8, 8888) TXD. Returns false if the input
	// isn't a (valid) mobile TXD.
	bool ConvertTxd(const uint8_t *in, size_t inSize, std::vector<uint8_t> &out);

	// Creates models/gta3.img + models/gta3.dir from the mobile files if they don't exist yet.
	// Returns true if a usable gta3.img/gta3.dir pair is present afterwards.
	bool PrepareModelsImg(void);
}
