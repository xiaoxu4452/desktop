// Change recognition (block-by-block signature caching) self-test: Quantifying read cost and correctness of readStonesSync.
//
// Semantics follow readboard v3.0.6 (LizzieYzy Next):
//   · BoardContentHash + RecognitionCacheEntry.Matches: The content has not changed ⇒ Use the last result directly without recalculating a cell.
//   · We add a layer of cell-by-cell signature ⇒ Only the cells whose pixels have really changed will run syncCellInfo (pixel-by-pixel statistics for the entire window)
//
// Usage: _build_test_sync_cache.ps1 is compiled and run to print the count and time consumption of each scenario.
#include "gbvision.h"

#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

using namespace gb;

static long long tickMs() {
    return (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency());
}

static void drawGrid(cv::Mat& img, const GeoLike& g, int n) {
    img.setTo(cv::Scalar(214, 176, 120));                     // Wooden base
    for (int i = 0; i < n; ++i) {
        int x = (int)std::lround(g.x_lines[i]);
        int y = (int)std::lround(g.y_lines[i]);
        cv::line(img, cv::Point(x, (int)g.y_lines.front()),
                 cv::Point(x, (int)g.y_lines.back()), cv::Scalar(40, 40, 40), 1, cv::LINE_AA);
        cv::line(img, cv::Point((int)g.x_lines.front(), y),
                 cv::Point((int)g.x_lines.back(), y), cv::Scalar(40, 40, 40), 1, cv::LINE_AA);
    }
}

static void drawStones(cv::Mat& img, const GeoLike& g,
                       const std::vector<std::pair<int,int>>& blacks,
                       const std::vector<std::pair<int,int>>& whites) {
    const int r = (int)std::lround(g.spacing * 0.44);
    for (const auto& b : blacks)
        cv::circle(img, cv::Point((int)std::lround(g.x_lines[b.first]),
                                  (int)std::lround(g.y_lines[b.second])),
                   r, cv::Scalar(20, 20, 20), cv::FILLED, cv::LINE_AA);
    for (const auto& w : whites)
        cv::circle(img, cv::Point((int)std::lround(g.x_lines[w.first]),
                                  (int)std::lround(g.y_lines[w.second])),
                   r, cv::Scalar(245, 245, 245), cv::FILLED, cv::LINE_AA);
}

struct ReadOut {
    int cellsRead = 0, cellsReused = 0, ms = 0;
    bool frameHit = false;
};

static cv::Mat makeImage(const GeoLike& g, int n, int side,
                             const std::vector<std::pair<int,int>>& b,
                             const std::vector<std::pair<int,int>>& w) {
    cv::Mat m = cv::Mat::zeros(side, side, CV_8UC3);
    drawGrid(m, g, n);
    drawStones(m, g, b, w);
    return m;
}

static ReadOut runRead(const cv::Mat& img, const GeoLike& g, const SyncRecogParams& p,
                       cv::Mat& board) {
    Json d;                              // Every time a new diag: Json::set is appended, reuse will read the old value
    const long long t0 = tickMs();
    readStonesSync(img, g, p, board, d);
    ReadOut o;
    o.ms = (int)(tickMs() - t0);
    if (const Json* v = d.find("sync_cells_read"))   o.cellsRead = (int)v->num;
    if (const Json* v = d.find("sync_cells_reused")) o.cellsReused = (int)v->num;
    if (const Json* v = d.find("sync_frame_hit"))    o.frameHit = v->b;
    return o;
}

int main() {
    const int n = 15;
    const double spacing = 64.0;
    const int margin = 48;
    const int side = (int)((n - 1) * spacing) + margin * 2;   // 992 × 992, the same level as the lock area of ​​a real machine

    GeoLike g;
    g.size = n;
    g.spacing = spacing;
    g.x_lines.resize(n);
    g.y_lines.resize(n);
    for (int i = 0; i < n; ++i) {
        g.x_lines[i] = margin + i * spacing;
        g.y_lines[i] = margin + i * spacing;
    }

    SyncRecogParams p;                   // Default 50/96/96/33/33 (= readboard default threshold)

    std::vector<std::pair<int,int>> blacks = {{7,7},{6,8},{8,6},{5,9},{9,5}};
    std::vector<std::pair<int,int>> whites = {{7,8},{8,7},{6,6},{5,5}};

    cv::Mat img = makeImage(g, n, side, blacks, whites);

    cv::Mat board;
    int fail = 0;

    // ---- 1 Cold start: must read full ----
    ReadOut r1 = runRead(img, g, p, board);
    int nb = 0, nw = 0;
    for (int y = 0; y < board.rows; ++y)
        for (int x = 0; x < board.cols; ++x) {
            int8_t v = board.at<int8_t>(y, x);
            if (v == BLACK) nb++;
            if (v == WHITE) nw++;
        }
    printf("[cold]  read=%d cells %dms  black=%d white=%d (want %d/%d)\n",
           r1.cellsRead, r1.ms, nb, nw, (int)blacks.size(), (int)whites.size());
    if (r1.cellsRead != n * n) { printf("  FAIL cold start must read all %d cells\n", n * n); fail++; }
    if (nb != (int)blacks.size() || nw != (int)whites.size()) { printf("  FAIL stone count\n"); fail++; }

    // ---- 2 same frame: The whole frame is hit, one frame is not read ----
    ReadOut r2 = runRead(img, g, p, board);
    printf("[same]  hit=%d read=%d reuse=%d %dms\n",
           (int)r2.frameHit, r2.cellsRead, r2.cellsReused, r2.ms);
    if (!r2.frameHit || r2.cellsRead != 0 || r2.cellsReused != n * n) {
        printf("  FAIL frame cache miss\n"); fail++;
    }

    // ---- 3 One extra piece: Only that cell should be reread (anti-aliasing may involve adjacent cells) ----
    blacks.push_back({10, 4});
    img = makeImage(g, n, side, blacks, whites);
    ReadOut r3 = runRead(img, g, p, board);
    int8_t at = board.at<int8_t>(4, 10);
    printf("[+1]    read=%d reuse=%d %dms  cell(10,4)=%d\n",
           r3.cellsRead, r3.cellsReused, r3.ms, (int)at);
    if (at != BLACK) { printf("  FAIL new stone not detected\n"); fail++; }
    if (r3.cellsRead < 1 || r3.cellsRead > 6) { printf("  FAIL changed-cell count out of range\n"); fail++; }

    // ---- 4 Stable state: 30 consecutive frames of the same picture ----
    const long long t40 = tickMs();
    for (int i = 0; i < 30; ++i) runRead(img, g, p, board);
    const long long ms30 = tickMs() - t40;
    printf("[x30]   %lldms total (%.2fms/frame)\n", ms30, ms30 / 30.0);

    // ---- 5 Change the threshold: the cache must be invalidated ----
    SyncRecogParams p2 = p;
    p2.blackPercent = 60;
    ReadOut r5 = runRead(img, g, p2, board);
    printf("[thr]   read=%d %dms (want %d, cache flushed)\n", r5.cellsRead, r5.ms, n * n);
    if (r5.cellsRead != n * n) { printf("  FAIL threshold change did not flush cache\n"); fail++; }

    // ---- 6 Tips: The status must be returned ----
    blacks.pop_back();
    img = makeImage(g, n, side, blacks, whites);
    ReadOut r6 = runRead(img, g, p, board);
    printf("[undo]  read=%d %dms  cell(10,4)=%d (want 0)\n",
           r6.cellsRead, r6.ms, (int)board.at<int8_t>(4, 10));
    if (board.at<int8_t>(4, 10) != EMPTY) { printf("  FAIL stone removal not detected\n"); fail++; }

    // ---- 7 Two-level fusion: the first frame (new positioning) uses its own reader, and the second frame (geometric multiplexing) automatically switches to the synchronization layer ----
    {
        img = makeImage(g, n, side, blacks, whites);
        ScanResult s1 = scanOnce(&img, n, ScanHint{}, {}, false, nullptr, nullptr, &p);
        ScanResult s2 = scanOnce(&img, n, ScanHint{}, {}, false, nullptr, nullptr, &p);
        auto readerOf = [](const ScanResult& r) {
            const Json* v = r.diag.find("reader");
            return v && v->type == Json::STR ? v->str : std::string("?");
        };
        const std::string r1 = readerOf(s1), r2 = readerOf(s2);
        printf("[stage] frame1=%s(%d黑/%d白) frame2=%s(%d黑/%d白)\n",
               r1.c_str(), (int)s1.black.size(), (int)s1.white.size(),
               r2.c_str(), (int)s2.black.size(), (int)s2.white.size());
        if (r1 != "self") { printf("  FAIL first frame should use self reader\n"); fail++; }
        if (r2 != "sync") { printf("  FAIL second frame should switch to sync\n"); fail++; }
        if (s1.black.size() != blacks.size() || s1.white.size() != whites.size()) {
            printf("  FAIL self reader stone count\n"); fail++;
        }
    }
    printf("\nresult: %s\n", fail ? "FAIL" : "ALL PASS");
    return fail ? 1 : 0;
}
