/* Vision - boardvision. */


#pragma once

#include "gb.h"

namespace gb {

struct GeoLike {
    int size = 15;
    double spacing = 0.0;
    std::vector<double> x_lines;
    std::vector<double> y_lines;
};

// Synchronization algorithm identification parameters (copied from synchronization/lizzieyzy-next-readboard
// RecognitionThresholds default value; configured by the host connection window "Recognition Parameters" floating layer).
struct SyncRecogParams {
    int grayOffset = 50;
    int blackOffset = 96;
    int whiteOffset = 96;
    int blackPercent = 33;
    int whitePercent = 33;
};

// Single cell statistics (percentage + trueWhite evidence)
struct SyncCell {
    int blackPercent = 0, whitePercent = 0;
    int pureWhitePercent = 0, almostWhitePercent = 0;
    bool trueWhite = false;
};
SyncCell syncCellInfo(const cv::Mat& rgb, int sx, int sy, int w, int h,
                      const SyncRecogParams& p);

// Synchronous algorithm chessboard positioning: returns intersection lines (xLines/yLines) and average grid distance; returns false if failed (upper layer falls back to adaptive board search)
bool locateBoardSync(const cv::Mat& rgb, int size,
                     std::vector<double>& xLines, std::vector<double>& yLines,
                     double& spacing, Json& diag);

// Synchronous algorithm reads cells one by one → int8_t board matrix (EMPTY=0 / BLACK=1 / WHITE=-1, same as gb.h constant)
// ★ 2026-10-19: allowRelax —— When not a single piece in the whole plate is determined, use "the measured peak value of this frame × 0.6" as the temporary threshold
//   Judge again (only for small chess piece screenshots: when the chess piece diameter ≈0.3 grid distance, the proportion of the grid is only ~28% <default 33%).
//   The path is only enabled in the image recognition single frame (forceSync); connection steady state = false, the behavior is exactly the same as before.
void readStonesSync(const cv::Mat& crop, const GeoLike& g, const SyncRecogParams& p,
                    cv::Mat& board, Json& diag, bool allowRelax = false);

// ★★ 2026-10-19: **Partial comparison reading** (the third set of discriminators, specializing in "you will be blind if you change the topic").
//   The synchronization algorithm uses **absolute** thresholds (black stones ≤96, white stones ≥255-whiteOffset), which naturally can only be adapted to wooden chessboards:
//   On a light-colored chessboard, the background of the entire square is ≥159 ⇒ All spaces are judged to be white; on a dark-colored chessboard, the black stones are only slightly darker than the background color ⇒ All black stones are lost.
//   Here it is changed to "based on the local background color of each intersection point": the brightness difference of the 4 small blocks in the center vs. the 4 small blocks in the diagonal corners,
//   Use the p90 adaptive thresholding of the overall |difference| - wooden plate/shallow plate/deep plate/cold color plate are treated equally.
//   Only use it when reading single frames (forceSync) and the synchronization results don't look trustworthy.
void readStonesLocal(const cv::Mat& crop, const GeoLike& g, cv::Mat& board, Json& diag);

// ★★ 2026-12-09: **Grid line occlusion reading** (the fourth set of discriminators, specializing in white background/same color disk).
//   The spaces retain the cross grid lines (diag-arm is large), and the chess pieces cover the lines (diag-arm≈0) - regardless of color;
//   Then use "the interior of the chess piece vs the background color of the four corners of the grid" to determine black and white. Automatically give up when the line is invisible (occl=false).
void readStonesOcclusion(const cv::Mat& crop, const GeoLike& g, cv::Mat& board,
                         Json& diag, const SyncRecogParams& p);

// ★★ 2026-12-09: **Adaptive reader** (fifth set of discriminators). Relative criteria rather than absolute thresholds:
//   Whether there are chess pieces depends on whether the grid lines are suppressed (|arm-diag| relative to the overall median). In black and white, look at the "center vs. four corner background"
//   The color difference 2-means boundary. Specializes in dark green/color themes (original 5 threshold will judge the entire game as black).
void readStonesAdaptive(const cv::Mat& crop, const GeoLike& g, cv::Mat& board, Json& diag);

// Read the move number on the chess piece; return the move array arranged by "number of moves (if all can be read) / center outward".
// Each item: {x, y, c (1 black 2 white), n (0 = not read), conf}
// ★ strict=true is only enabled in a single frame of image recognition (spend a little more time to read low contrast/color numbers), and the connection is stable and passes false.
Json readStoneMoveNumbers(const cv::Mat& crop, const GeoLike& g, cv::Mat& board,
                          bool strict = false);

struct BgEstimate {
    cv::Mat field;      
    int bg0 = 200;      
    double sigma = 0.0; 
};

double noiseSigma(const cv::Mat& diff16);

BgEstimate estimateBackground(const cv::Mat& gray, double spacing);

bool plateauLikeMed(double outMed, double ref);
bool quadsPlateauVals(const std::vector<double>& quadMeds, double ref);
bool plateauGateVeto(bool outPlateau, double ref, double edge);

void readStonesAdaptive(const cv::Mat& rgb, const GeoLike& geo,
                        cv::Mat& board, cv::Mat& conf, Json& diag);

int stripBorderArtifacts(cv::Mat& board, cv::Mat* conf, double minRatio = 0.80);
Json invariants(const cv::Mat& board);

cv::Mat autoCanny(const cv::Mat& gray, double sigma = 0.33);

bool locateGridHough(const cv::Mat& gray, int lineCount,
                     std::vector<double>& xs, std::vector<double>& ys, double& residual);

struct DetectionError {
    std::string msg;
    explicit DetectionError(const std::string& m) : msg(m) {}
};

Geometry locateBoard(const cv::Mat& rgb, int lineCount);
Geometry geometryFromRect(const cv::Mat& rgb, int x1, int y1, int x2, int y2,
                          int lineCount, const std::string& source, bool lock);
double gridLiveness(const cv::Mat& rgb, const Geometry& geo);
void readStonesLegacy(const cv::Mat& rgb, const Geometry& geo, int bgLevel,
                      cv::Mat& board, cv::Mat& conf);

struct ScanResult {
    bool ok = true;
    bool found = false;
    double ox = 0, oy = 0;             
    Json geometry;                     
    Json boardRect;                    
    std::vector<std::pair<int, int>> black, white;   
    Json moveOrder;                     // Chess piece hand number/sort from center to bottom
    bool suspect = false;
    int multiBoard = 0;
    Json diag;
    cv::Mat crop;                      
};

bool captureScreen(cv::Mat& rgb, int& ox, int& oy);

// Only capture the specified rectangle (CPU/GDI): Only the framed area will be viewed in each shot in the steady state of the connection, eliminating the fixed overhead of full-screen capture + full-screen conversion.
// If it crosses the boundary or fails to capture, it returns false, and the caller returns to the full screen captureScreen.
bool captureScreenRect(cv::Mat& rgb, int& ox, int& oy, int x, int y, int w, int h);

struct ScanHint { bool has = false; double x = 0, y = 0, w = 0, h = 0; };
struct ExcludeRect { int x = 0, y = 0, w = 0, h = 0; };

struct LockedGeo {
    bool has = false;
    std::vector<double> xLines, yLines;    
    double spacing = 0;
};

// ★ 2026-10-19: forceSync - Single frames must also be read using the synchronization algorithm.
//   The connection window is a "continuous frame": the first frame is home positioning + home reading, and the sync is switched from the second frame (geometric multiplexing) (see gbscreen.cpp
//   Two-level fusion instructions for finishWithGeometry). The picture recognition window is an independent picture (single frame) every time. If the old caliber is used, it will always be
//   Cannot enter sync branch ⇒ Dragging those 5 thresholds has no effect. When forceSync=true, the liveness gate is ignored and sync is used directly.
//   (When sync determines that the whole plate is of the same color, that is, swamped, there is still a chance to return to the self-made reading).
ScanResult scanOnce(const cv::Mat* rgbIn, int size, const ScanHint& hint,
                    const std::vector<ExcludeRect>& exclude, bool probe,
                    const std::vector<int>* region,
                    const LockedGeo* locked = nullptr,
                    const SyncRecogParams* sync = nullptr,
                    bool forceSync = false);

struct BoardRectCand {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    double step = 0;
    double score = 0;
};
std::vector<BoardRectCand> snapBoardRects(const cv::Mat& gray, int lineCount, int topn);

Json recognize(const std::string& imageB64, int size, bool allowSnap = true);

Json recognizeWulin(const Json& geo, const Json& win, int size);

}  
