#pragma once

#include "lego/types.hpp"

#include <cstdint>
#include <vector>

namespace lego {

struct ImageBuffer {
  int width = 0;
  int height = 0;
  std::vector<int> argb;
};

int studCountFor(int srcWidth, int srcHeight, int blockSize);
int blockSizeForTargetStuds(int srcWidth, int srcHeight, int targetStuds);
int gridHeightFor(int srcWidth, int srcHeight, int targetStudWidth);

ImageBuffer toStudGridByBlockSize(const int* src, int sw, int sh, int blockSize);
ImageBuffer toStudGrid(const int* src, int sw, int sh, int targetStudWidth);

/** Area-average the source into an explicit tw x th stud grid (clamped to the source size). */
ImageBuffer toStudGridExact(const int* src, int sw, int sh, int tw, int th);

/**
 * Benchmark sizing rule: the longer source side gets `longestSideStuds` studs,
 * the shorter side follows the aspect ratio (rounded, at least 1).
 */
void gridSizeForLongestSide(int srcWidth, int srcHeight, int longestSideStuds, int* gridWidth,
                            int* gridHeight);

}  // namespace lego
