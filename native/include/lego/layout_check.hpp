#pragma once

#include "lego/packers.hpp"
#include "lego/types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace lego {

struct LayoutCheck {
  bool ok = false;
  /** First rule that failed, empty when ok. */
  std::string error;
  int coveredStuds = 0;
  /**
   * Accepted 1x1 plates (part 3024) whose color does not list that part in the
   * catalog. See validateLayout.
   */
  int unlisted1x1 = 0;
};

/**
 * Independent check of a solver's layout against the grid it was given:
 * every part inside the grid, a footprint the catalog lists for that color,
 * one color under each part, no overlaps, and every present stud covered
 * exactly once.
 *
 * One exception to "listed in the catalog": a 1x1 plate (part 3024) is
 * accepted in any color, because the packers place it as a last resort when a
 * color lists no fitting footprint. Those plates are counted in
 * `unlisted1x1` rather than rejected.
 */
LayoutCheck validateLayout(const PlateCatalog& catalog, const StudGrid& studs,
                           const std::vector<PlacedPart>& placed);

/** FNV-1a 64-bit, chainable through `seed`. */
uint64_t fnv1a64(const void* data, size_t size, uint64_t seed = 0xcbf29ce484222325ULL);
uint64_t fnv1a64(const std::string& text, uint64_t seed = 0xcbf29ce484222325ULL);
std::string hex64(uint64_t value);

/** Fingerprint of the quantized grid: dimensions plus the color id of each stud. */
uint64_t gridHash(const StudGrid& studs);

/** Fingerprint of a layout that does not depend on the order parts were emitted in. */
uint64_t layoutHash(const std::vector<PlacedPart>& placed);

/** Size in studs of the largest same-color 4-connected region. */
int largestComponent(const StudGrid& studs);

}  // namespace lego
