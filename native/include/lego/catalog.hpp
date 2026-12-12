#pragma once

#include "lego/color_matcher.hpp"
#include "lego/types.hpp"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lego {

struct Catalog {
  std::vector<LegoElement> palette;
  PlateCatalog plates;
  std::string dbPath;
};

bool isTransparentFlag(const std::string& isTrans);
LegoElement makeElement(const std::string& partNum, int colorId,
                        const std::string& colorName, const std::string& rgbHex);
Catalog loadCatalog(const std::string& dbPath);

/**
 * Small in-memory catalog for smoke tests and CI where the gitignored
 * `bricks.db` is absent: eight opaque Rebrickable colors, every plate
 * footprint available in each. `dbPath` is "builtin-smoke". Results from it
 * are not comparable to runs on the real catalog.
 */
Catalog makeSmokeCatalog();

/** Content fingerprint of a loaded catalog (palette and per-color footprints), hex. */
std::string catalogFingerprint(const Catalog& catalog);

std::vector<PaletteEntry> paletteRgb(const std::vector<LegoElement>& palette);

}  // namespace lego
