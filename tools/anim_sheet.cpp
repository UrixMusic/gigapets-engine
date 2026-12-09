// anim_sheet.cpp - renders ROM animations as contact sheets, to see what a sprite animation is.
// Usage: anim_sheet <rom> <out folder> <animId>[,pal] ...   (numbers may be 0x..; ",pal" forces a palette, otherwise the animation's own
//        palette is used, and for animations whose palette is missing or odd the three pet palettes are tried too)
// Writes <out>/anim_<id>_pal<hex>.png: every frame side by side (bottom-aligned, 3x, on grey), and prints each frame's size and offsets.
#include "../src/loaders/import.hpp"
#include "../src/loaders/png.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace gp;

static bool sheet(const Rom &rom, int animId, int palId, const std::string &out)
{
    const uint32_t rec = kAnimTable + uint32_t(animId) * 5;
    if (rec + 5 > rom.sizeWords())
        return false;
    const int start = rom.u16(rec), end = rom.u16(rec + 1);
    if (end <= start || end - start > 256)
    {
        std::printf("anim %d: no frames (start %d end %d)\n", animId, start, end);
        return false;
    }
    Palette pal;
    const bool havePal = readPalette(rom, palId, pal);
    std::vector<std::vector<uint8_t>> rgba;
    std::vector<DecodedSprite> sp;
    int W = 0, H = 0;
    for (int sid = start; sid < end; ++sid)
    {
        DecodedSprite s;
        if (!decodeSprite(rom, sid, s))
            continue;
        std::vector<uint8_t> px;
        toRGBA(s, havePal ? &pal : nullptr, false, px);
        W += s.w + 2;
        H = std::max(H, s.h);
        sp.push_back(s);
        rgba.push_back(std::move(px));
    }
    if (sp.empty())
        return false;
    const int S = 3, cw = (W + 2) * S, ch = (H + 4) * S;
    std::vector<uint8_t> img(size_t(cw) * ch * 4);
    for (size_t i = 0; i < img.size(); i += 4)
        img[i] = img[i + 1] = img[i + 2] = 90, img[i + 3] = 255;
    int x = 2;
    for (size_t k = 0; k < sp.size(); ++k)
    {
        const DecodedSprite &s = sp[k];
        for (int yy = 0; yy < s.h; ++yy)
            for (int xx = 0; xx < s.w; ++xx)
            {
                const uint8_t *p = &rgba[k][(size_t(yy) * s.w + xx) * 4];
                if (!p[3])
                    continue;
                for (int dy = 0; dy < S; ++dy)
                    for (int dx = 0; dx < S; ++dx)
                    {
                        uint8_t *o = &img[(size_t((H - s.h + yy + 2) * S + dy) * cw + (x + xx) * S + dx) * 4];
                        o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = 255;
                    }
            }
        std::printf("  frame %zu: sprite %d  %dx%d  anchor (%d,%d)\n", k, start + int(k), s.w, s.h, s.anchorX, s.anchorY);
        x += s.w + 2;
    }
    char name[96];
    std::snprintf(name, sizeof name, "anim_%d_pal%x.png", animId, palId);
    const std::string path = out + "/" + name;
    if (!writePng(path, cw, ch, img))
        return false;
    std::printf("anim %d (0x%x) palette 0x%x%s: %zu frames -> %s\n", animId, animId, palId, havePal ? "" : " (not found: grey)", sp.size(), path.c_str());
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 4)
    {
        std::printf("usage: anim_sheet <rom> <out folder> <animId>[,pal] ...\n");
        return 1;
    }
    try
    {
        Rom rom(argv[1]);
        std::filesystem::create_directories(argv[2]);
        for (int i = 3; i < argc; ++i)
        {
            char *e = nullptr;
            const int id = int(std::strtol(argv[i], &e, 0));
            if (*e == ',')
            {
                sheet(rom, id, int(std::strtol(e + 1, nullptr, 0)), argv[2]);
                continue;
            }
            const int own = int(rom.u16(kAnimTable + uint32_t(id) * 5 + 2));
            std::vector<int> pals{own};
            for (int p : {0x1df, 0x1e1, 0x1e0})
                if (p != own)
                    pals.push_back(p);
            for (int p : pals)
                sheet(rom, id, p, argv[2]);
        }
    }
    catch (const std::exception &e)
    {
        std::printf("error: %s\n", e.what());
        return 1;
    }
    return 0;
}
