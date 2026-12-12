#include "lego/layout_check.hpp"

#include <algorithm>
#include <cstdio>
#include <tuple>

namespace lego {
namespace {

std::string describe(const PlacedPart& p) {
  return p.partNum + " " + std::to_string(p.w) + "x" + std::to_string(p.h) + " at (" +
         std::to_string(p.x) + "," + std::to_string(p.y) + ") color " +
         std::to_string(p.colorId);
}

bool footprintListed(const PlateCatalog& catalog, const PlacedPart& p) {
  for (const PlateSize& size : catalog.footprintsForColor(p.colorId)) {
    if (size.partNum == p.partNum && size.w == p.w && size.h == p.h) {
      return true;
    }
  }
  return false;
}

/** Little-endian bytes, so fingerprints agree across architectures. */
void hashInt(uint64_t& h, int64_t v) {
  unsigned char bytes[8];
  uint64_t u = static_cast<uint64_t>(v);
  for (int i = 0; i < 8; i++) {
    bytes[i] = static_cast<unsigned char>((u >> (8 * i)) & 0xFFu);
  }
  h = fnv1a64(bytes, sizeof(bytes), h);
}

}  // namespace

LayoutCheck validateLayout(const PlateCatalog& catalog, const StudGrid& studs,
                           const std::vector<PlacedPart>& placed) {
  LayoutCheck out;
  const int h = static_cast<int>(studs.size());
  const int w = h > 0 ? static_cast<int>(studs[0].size()) : 0;
  std::vector<char> covered(static_cast<size_t>(w) * static_cast<size_t>(h), 0);

  for (const PlacedPart& p : placed) {
    if (p.w < 1 || p.h < 1) {
      out.error = "empty footprint: " + describe(p);
      return out;
    }
    if (p.x < 0 || p.y < 0 || p.x + p.w > w || p.y + p.h > h) {
      out.error = "out of bounds: " + describe(p);
      return out;
    }
    if (!footprintListed(catalog, p)) {
      if (p.partNum == DEFAULT_STUD_PART && p.w == 1 && p.h == 1) {
        out.unlisted1x1++;
      } else {
        out.error = "footprint not in catalog for this color: " + describe(p);
        return out;
      }
    }
    for (int dy = 0; dy < p.h; dy++) {
      for (int dx = 0; dx < p.w; dx++) {
        const LegoElement& el = studs[p.y + dy][p.x + dx];
        if (!el.present || el.colorId != p.colorId) {
          out.error = "color mismatch under " + describe(p);
          return out;
        }
        char& cell = covered[static_cast<size_t>(p.y + dy) * w + (p.x + dx)];
        if (cell) {
          out.error = "overlap at (" + std::to_string(p.x + dx) + "," +
                      std::to_string(p.y + dy) + ") by " + describe(p);
          return out;
        }
        cell = 1;
        out.coveredStuds++;
      }
    }
  }

  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      if (studs[y][x].present && !covered[static_cast<size_t>(y) * w + x]) {
        out.error =
            "uncovered stud at (" + std::to_string(x) + "," + std::to_string(y) + ")";
        return out;
      }
    }
  }
  out.ok = true;
  return out;
}

uint64_t fnv1a64(const void* data, size_t size, uint64_t seed) {
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  uint64_t h = seed;
  for (size_t i = 0; i < size; i++) {
    h ^= bytes[i];
    h *= 0x100000001b3ULL;
  }
  return h;
}

uint64_t fnv1a64(const std::string& text, uint64_t seed) {
  return fnv1a64(text.data(), text.size(), seed);
}

std::string hex64(uint64_t value) {
  char buf[17];
  std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(value));
  return buf;
}

uint64_t gridHash(const StudGrid& studs) {
  uint64_t h = 0xcbf29ce484222325ULL;
  const int rows = static_cast<int>(studs.size());
  const int cols = rows > 0 ? static_cast<int>(studs[0].size()) : 0;
  hashInt(h, cols);
  hashInt(h, rows);
  for (const auto& row : studs) {
    for (const LegoElement& el : row) {
      hashInt(h, el.present ? el.colorId : -1);
    }
  }
  return h;
}

uint64_t layoutHash(const std::vector<PlacedPart>& placed) {
  std::vector<const PlacedPart*> order;
  order.reserve(placed.size());
  for (const PlacedPart& p : placed) {
    order.push_back(&p);
  }
  std::sort(order.begin(), order.end(), [](const PlacedPart* a, const PlacedPart* b) {
    return std::tie(a->y, a->x, a->w, a->h, a->colorId, a->partNum) <
           std::tie(b->y, b->x, b->w, b->h, b->colorId, b->partNum);
  });
  uint64_t h = 0xcbf29ce484222325ULL;
  hashInt(h, static_cast<int64_t>(placed.size()));
  for (const PlacedPart* p : order) {
    hashInt(h, p->x);
    hashInt(h, p->y);
    hashInt(h, p->w);
    hashInt(h, p->h);
    hashInt(h, p->colorId);
    h = fnv1a64(p->partNum, h);
    hashInt(h, -1);
  }
  return h;
}

int largestComponent(const StudGrid& studs) {
  const int h = static_cast<int>(studs.size());
  const int w = h > 0 ? static_cast<int>(studs[0].size()) : 0;
  std::vector<std::vector<char>> visited(static_cast<size_t>(h),
                                         std::vector<char>(static_cast<size_t>(w), 0));
  int best = 0;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      if (visited[y][x] || !studs[y][x].present) {
        continue;
      }
      auto cells = flood(studs, visited, x, y, studs[y][x].colorId, w, h);
      best = std::max(best, static_cast<int>(cells.size()));
    }
  }
  return best;
}

}  // namespace lego
