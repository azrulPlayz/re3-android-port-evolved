#include "mobileassets.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <string>
#include <ctype.h>

#ifdef MOBILEASSETS_STANDALONE
// used by the offline test tool
#define MA_FOPEN(path, mode) fopen(path, mode)
#define MA_LOG(...) printf(__VA_ARGS__)
#else
#include "common.h"
#include "crossplatform.h"
#ifdef fcaseopen
#define MA_FOPEN(path, mode) fcaseopen(path, mode)
#else
#define MA_FOPEN(path, mode) fopen(path, mode)
#endif
#define MA_LOG(...) debug(__VA_ARGS__)
#endif

namespace MobileAssets
{

static const uint32_t ID_STRUCT = 0x01;
static const uint32_t ID_EXTENSION = 0x03;
static const uint32_t ID_TEXTURENATIVE = 0x15;
static const uint32_t ID_TEXDICTIONARY = 0x16;

// RenderWare version stamp used by the PC version of GTA III (3.1.0.0 / 3.2)
static const uint32_t PC_VERSION = 0x0800FFFF;

// Platform ids found in the mobile files: 9 = DXT, 10 = PVR, 11 = ATC, 12 = uncompressed.
// Only the uncompressed one is handled.
static const uint32_t MOBILE_PLATFORM_UNC = 12;
static const uint32_t PLATFORM_D3D8 = 8;

// Offsets inside the mobile native texture struct
static const size_t MT_PLATFORM = 0x00;
static const size_t MT_FILTER = 0x04;
static const size_t MT_ADDRU = 0x08;
static const size_t MT_ADDRV = 0x0C;
static const size_t MT_NAME = 0x20;
static const size_t MT_MASK = 0x40;
static const size_t MT_NUMLEVELS = 0x60;
static const size_t MT_HASALPHA = 0x62;
static const size_t MT_WIDTH = 0x64;
static const size_t MT_HEIGHT = 0x66;
static const size_t MT_DATASIZE = 0x6C;
static const size_t MT_PIXELS = 0x74;	// 4 unused bytes follow the size field

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static inline void wr32(std::vector<uint8_t> &o, uint32_t v)
{
	o.push_back(v & 0xFF); o.push_back((v >> 8) & 0xFF); o.push_back((v >> 16) & 0xFF); o.push_back((v >> 24) & 0xFF);
}
static inline void wr16(std::vector<uint8_t> &o, uint16_t v)
{
	o.push_back(v & 0xFF); o.push_back((v >> 8) & 0xFF);
}
static inline void patch32(std::vector<uint8_t> &o, size_t at, uint32_t v)
{
	o[at] = v & 0xFF; o[at+1] = (v >> 8) & 0xFF; o[at+2] = (v >> 16) & 0xFF; o[at+3] = (v >> 24) & 0xFF;
}

static void
writeChunkHeader(std::vector<uint8_t> &o, uint32_t id, uint32_t size)
{
	wr32(o, id);
	wr32(o, size);
	wr32(o, PC_VERSION);
}

bool
ConvertTxd(const uint8_t *in, size_t inSize, std::vector<uint8_t> &out)
{
	out.clear();
	if(inSize < 28 || rd32(in) != ID_TEXDICTIONARY)
		return false;
	if(rd32(in + 12) != ID_STRUCT || rd32(in + 16) != 4)
		return false;
	uint32_t count = rd16(in + 24);

	size_t pos = 28;
	out.reserve(inSize * 2 + 64);
	writeChunkHeader(out, ID_TEXDICTIONARY, 0);	// size patched at the end
	writeChunkHeader(out, ID_STRUCT, 4);
	wr16(out, (uint16_t)count);
	wr16(out, 0);

	for(uint32_t t = 0; t < count; t++){
		if(pos + 24 > inSize || rd32(in + pos) != ID_TEXTURENATIVE || rd32(in + pos + 12) != ID_STRUCT){
			out.clear(); return false;
		}
		uint32_t ss = rd32(in + pos + 16);
		size_t st = pos + 24;
		if(ss < MT_PIXELS || st + ss > inSize){
			out.clear(); return false;
		}
		const uint8_t *s = in + st;
		if(rd32(s + MT_PLATFORM) != MOBILE_PLATFORM_UNC){
			// DXT/PVR/ATC variants are not supported
			out.clear(); return false;
		}
		uint32_t numLevels = s[MT_NUMLEVELS];
		bool hasAlpha = s[MT_HASALPHA] != 0;
		uint32_t width = rd16(s + MT_WIDTH), height = rd16(s + MT_HEIGHT);
		uint32_t dataSize = rd32(s + MT_DATASIZE);
		if(numLevels == 0 || numLevels > 16 || width == 0 || height == 0 || MT_PIXELS + dataSize > ss){
			out.clear(); return false;
		}

		// check that the mip chain adds up to the data size (16 bit pixels)
		uint64_t expect = 0;
		for(uint32_t l = 0; l < numLevels; l++){
			uint32_t w = width >> l, h = height >> l;
			if(w == 0) w = 1;
			if(h == 0) h = 1;
			expect += (uint64_t)w * h * 2;
		}
		if(expect != dataSize){
			out.clear(); return false;
		}

		// output D3D8 native texture (8888)
		size_t nativeStart = out.size();
		writeChunkHeader(out, ID_TEXTURENATIVE, 0);	// patched below
		size_t structStart = out.size();
		writeChunkHeader(out, ID_STRUCT, 0);		// patched below
		wr32(out, PLATFORM_D3D8);
		uint32_t filter = rd32(s + MT_FILTER) & 0xFF;
		uint32_t au = rd32(s + MT_ADDRU) & 0xF, av = rd32(s + MT_ADDRV) & 0xF;
		wr32(out, filter | (au << 8) | (av << 12));
		out.insert(out.end(), s + MT_NAME, s + MT_NAME + 32);
		out.insert(out.end(), s + MT_MASK, s + MT_MASK + 32);
		// make sure names are terminated and don't contain the 0xCC padding of the mobile format
		for(int k = 0; k < 2; k++){
			uint8_t *nm = &out[out.size() - 64 + k * 32];
			bool term = false;
			for(int i = 0; i < 32; i++){
				if(nm[i] == 0) term = true;
				if(term) nm[i] = 0;
			}
			nm[31] = 0;
		}
		uint32_t rasterFormat = 0x0500;			// 8888
		if(numLevels > 1) rasterFormat |= 0x8000;	// mipmaps
		wr32(out, rasterFormat);
		wr32(out, hasAlpha ? 1 : 0);
		wr16(out, (uint16_t)width);
		wr16(out, (uint16_t)height);
		out.push_back(32);				// depth
		out.push_back((uint8_t)numLevels);
		out.push_back(4);				// raster type: texture
		out.push_back(0);				// no compression

		const uint8_t *px = s + MT_PIXELS;
		for(uint32_t l = 0; l < numLevels; l++){
			uint32_t w = width >> l, h = height >> l;
			if(w == 0) w = 1;
			if(h == 0) h = 1;
			wr32(out, w * h * 4);
			for(uint32_t i = 0; i < w * h; i++){
				uint16_t v = rd16(px);
				px += 2;
				uint8_t r, g, b, a;
				if(hasAlpha){
					// BGRA4444 (most significant nibble is blue)
					b = ((v >> 12) & 0xF) * 17;
					g = ((v >> 8) & 0xF) * 17;
					r = ((v >> 4) & 0xF) * 17;
					a = (v & 0xF) * 17;
				}else{
					// BGR565
					uint32_t b5 = (v >> 11) & 0x1F, g6 = (v >> 5) & 0x3F, r5 = v & 0x1F;
					b = (uint8_t)((b5 << 3) | (b5 >> 2));
					g = (uint8_t)((g6 << 2) | (g6 >> 4));
					r = (uint8_t)((r5 << 3) | (r5 >> 2));
					a = 255;
				}
				out.push_back(b); out.push_back(g); out.push_back(r); out.push_back(a);
			}
		}

		// struct size is everything after its header, native size also includes the extension chunk
		patch32(out, structStart + 4, (uint32_t)(out.size() - structStart - 12));
		writeChunkHeader(out, ID_EXTENSION, 0);
		patch32(out, nativeStart + 4, (uint32_t)(out.size() - nativeStart - 12));

		// advance to the extension chunk of the input and skip it
		pos = st + ss;
		if(pos + 12 > inSize || rd32(in + pos) != ID_EXTENSION){
			out.clear(); return false;
		}
		pos += 12 + rd32(in + pos + 4);
	}

	// dictionary extension chunk, the PC files have one too
	writeChunkHeader(out, ID_EXTENSION, 0);
	patch32(out, 4, (uint32_t)(out.size() - 12));
	return true;
}

// IMG version 1: a .dir file with 32 byte entries (offset, size in sectors, 24 byte name)
static const uint32_t SECTOR = 2048;

struct DirEntry {
	uint32_t offset;	// in sectors
	uint32_t size;		// in sectors
	char name[24];
};

static bool
fileExists(const char *path)
{
	FILE *f = MA_FOPEN(path, "rb");
	if(f == NULL) return false;
	fclose(f);
	return true;
}

static bool
endsWithTxd(const char *name)
{
	size_t l = strnlen(name, 24);
	if(l < 4) return false;
	const char *e = name + l - 4;
	return e[0] == '.' && (e[1] == 't' || e[1] == 'T') && (e[2] == 'x' || e[2] == 'X') && (e[3] == 'd' || e[3] == 'D');
}

// lower case copy of the end of a string for suffix tests
static bool
endsWithNoCase(const char *s, const char *suffix)
{
	size_t ls = strlen(s), lx = strlen(suffix);
	if(ls < lx) return false;
	for(size_t i = 0; i < lx; i++)
		if(tolower((unsigned char)s[ls - lx + i]) != tolower((unsigned char)suffix[i]))
			return false;
	return true;
}

// Converts loose mobile TXDs (fonts.txd, hud.txd, ...) found in a directory to the PC format, in place.
// TXDs that are already in the PC format are left alone, so this is cheap on later starts.
static void
convertLooseTxds(const char *dir)
{
	DIR *d = opendir(dir);
	if(d == NULL) return;
	while(struct dirent *e = readdir(d)){
		const char *name = e->d_name;
		if(!endsWithNoCase(name, ".txd")) continue;
		// per-GPU variants of the mobile textures are not used
		if(endsWithNoCase(name, "_unc.txd") || endsWithNoCase(name, "_dxt.txd") ||
		   endsWithNoCase(name, "_atc.txd") || endsWithNoCase(name, "_pvr.txd")) continue;

		std::string path = std::string(dir) + "/" + name;
		FILE *f = fopen(path.c_str(), "rb");
		if(f == NULL) continue;

		// cheap check: look at the platform id of the first texture only
		uint8_t head[64];
		size_t got = fread(head, 1, sizeof(head), f);
		if(got < sizeof(head) || rd32(head) != ID_TEXDICTIONARY || rd32(head + 52) != MOBILE_PLATFORM_UNC){
			fclose(f);
			continue;
		}

		fseek(f, 0, SEEK_END);
		long size = ftell(f);
		fseek(f, 0, SEEK_SET);
		std::vector<uint8_t> in((size_t)size), out;
		bool readOk = size > 0 && fread(&in[0], 1, in.size(), f) == in.size();
		fclose(f);
		if(!readOk || !ConvertTxd(&in[0], in.size(), out)){
			MA_LOG("Couldn't convert %s\n", path.c_str());
			continue;
		}

		// write to a temporary file first so a half written file never replaces the original
		std::string tmp = path + ".tmp";
		FILE *o = fopen(tmp.c_str(), "wb");
		if(o == NULL) continue;
		bool wrote = fwrite(&out[0], 1, out.size(), o) == out.size();
		fclose(o);
		if(wrote && rename(tmp.c_str(), path.c_str()) == 0)
			MA_LOG("Converted %s\n", path.c_str());
		else
			remove(tmp.c_str());
	}
	closedir(d);
}

bool
PrepareModelsImg(void)
{
	// loose textures (fonts, hud, ...) first, the game needs them right after start up
	static const char *dirs[] = { "models", "Models", "MODELS", "txd", "TXD", "Txd" };
	for(size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
		convertLooseTxds(dirs[i]);

	if(fileExists("models/gta3.img") && fileExists("models/gta3.dir"))
		return true;

	FILE *din = MA_FOPEN("models/gta3_unc.dir", "rb");
	FILE *iin = MA_FOPEN("models/gta3_unc.img", "rb");
	if(din == NULL || iin == NULL){
		if(din) fclose(din);
		if(iin) fclose(iin);
		return false;
	}

	fseek(din, 0, SEEK_END);
	long dirBytes = ftell(din);
	fseek(din, 0, SEEK_SET);
	uint32_t numEntries = (uint32_t)(dirBytes / 32);
	std::vector<uint8_t> dirIn((size_t)numEntries * 32);
	if(numEntries == 0 || fread(&dirIn[0], 1, dirIn.size(), din) != dirIn.size()){
		fclose(din); fclose(iin);
		return false;
	}
	fclose(din);

	FILE *iout = MA_FOPEN("models/gta3.img", "wb");
	if(iout == NULL){
		fclose(iin);
		return false;
	}

	MA_LOG("Converting mobile gta3_unc.img (%u entries), this only happens once...\n", numEntries);

	std::vector<DirEntry> dirOut(numEntries);
	std::vector<uint8_t> buf, conv;
	std::vector<uint8_t> pad(SECTOR, 0);
	uint32_t sector = 0;
	uint32_t converted = 0, copied = 0, failed = 0;
	bool ok = true;

	for(uint32_t i = 0; i < numEntries && ok; i++){
		DirEntry e;
		memcpy(&e.offset, &dirIn[i * 32], 4);
		memcpy(&e.size, &dirIn[i * 32 + 4], 4);
		memcpy(e.name, &dirIn[i * 32 + 8], 24);
		// the file is little endian, so is every platform we run on

		buf.resize((size_t)e.size * SECTOR);
		fseek(iin, (long)((uint64_t)e.offset * SECTOR), SEEK_SET);
		if(e.size != 0 && fread(&buf[0], 1, buf.size(), iin) != buf.size()){
			ok = false;
			break;
		}

		const uint8_t *data = buf.empty() ? NULL : &buf[0];
		size_t dataSize = buf.size();
		if(endsWithTxd(e.name) && ConvertTxd(data, buf.size(), conv)){
			data = &conv[0];
			dataSize = conv.size();
			converted++;
		}else if(endsWithTxd(e.name)){
			failed++;
			copied++;
		}else
			copied++;

		uint32_t newSectors = (uint32_t)((dataSize + SECTOR - 1) / SECTOR);
		if(dataSize != 0 && fwrite(data, 1, dataSize, iout) != dataSize){
			ok = false;
			break;
		}
		size_t padBytes = (size_t)newSectors * SECTOR - dataSize;
		if(padBytes != 0 && fwrite(&pad[0], 1, padBytes, iout) != padBytes){
			ok = false;
			break;
		}

		dirOut[i].offset = sector;
		dirOut[i].size = newSectors;
		memcpy(dirOut[i].name, e.name, 24);
		sector += newSectors;

		if(i % 500 == 0)
			MA_LOG("  %u / %u\n", i, numEntries);
	}
	fclose(iin);
	fclose(iout);

	if(!ok){
		MA_LOG("Converting gta3_unc.img failed\n");
		return false;
	}

	// the directory is written last: if it exists the image is complete
	FILE *dout = MA_FOPEN("models/gta3.dir", "wb");
	if(dout == NULL)
		return false;
	for(uint32_t i = 0; i < numEntries; i++){
		uint8_t ent[32];
		memcpy(ent, &dirOut[i].offset, 4);
		memcpy(ent + 4, &dirOut[i].size, 4);
		memcpy(ent + 8, dirOut[i].name, 24);
		fwrite(ent, 1, 32, dout);
	}
	fclose(dout);

	MA_LOG("Converted %u TXDs, copied %u other files (%u TXDs couldn't be converted)\n", converted, copied - failed, failed);
	return true;
}

}
