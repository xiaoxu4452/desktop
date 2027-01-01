/* Vision - boardscreen. */


#include "gbvision.h"
#include "gbcnn.h"

#include <windows.h>
#include <shellscalingapi.h>
#include <cmath>
#include <limits>

#include <d3d11.h>
#include <dxgi1_2.h>

namespace gb {

namespace {

inline int iRound(double v) { return (int)std::nearbyint(v); }
inline double npRound(double v) { return std::nearbyint(v); }

int screenOx = 0, screenOy = 0;

BOOL CALLBACK enumMonitorProc(HMONITOR, HDC, LPRECT, LPARAM) { return TRUE; }

inline long long nowMs() {
    return (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency());
}

inline bool gbNoDxgi() {
    static const bool off = [] {
        char v[4] = {0};
        return GetEnvironmentVariableA("GB_NO_DXGI", v, sizeof(v)) > 0 && v[0] == '1';
    }();
    return off;
}

struct DxgiCapturer {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGIOutputDuplication* dup = nullptr;
    ID3D11Texture2D* staging = nullptr;
    int w = 0, h = 0, ox = 0, oy = 0;
    bool tried = false;        
    bool usable = false;       
    bool lost = false;         
    bool everWorked = false;   
    cv::Mat last;              

    void ReleaseAll() {
        if (staging) { staging->Release(); staging = nullptr; }
        if (dup) { dup->Release(); dup = nullptr; }
        if (ctx) { ctx->Release(); ctx = nullptr; }
        if (dev) { dev->Release(); dev = nullptr; }
        last.release();
        usable = false;
    }

    bool Init() {
        int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (vw <= 0 || vh <= 0) return false;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (FAILED(hr) || !dev || !ctx) { ReleaseAll(); return false; }
        IDXGIDevice* dxgiDev = nullptr;
        if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev)) || !dxgiDev) {
            ReleaseAll();
            return false;
        }
        IDXGIAdapter* ad = nullptr;
        hr = dxgiDev->GetAdapter(&ad);
        dxgiDev->Release();
        if (FAILED(hr) || !ad) { ReleaseAll(); return false; }
        bool matched = false;
        for (UINT i = 0; i < 16 && !matched; ++i) {
            IDXGIOutput* out = nullptr;
            if (ad->EnumOutputs(i, &out) != S_OK || !out) break;
            DXGI_OUTPUT_DESC od;
            ZeroMemory(&od, sizeof(od));
            if (SUCCEEDED(out->GetDesc(&od)) && od.AttachedToDesktop) {
                const RECT& r = od.DesktopCoordinates;
                if ((int)r.left == vx && (int)r.top == vy &&
                    (int)(r.right - r.left) == vw && (int)(r.bottom - r.top) == vh) {
                    IDXGIOutput1* o1 = nullptr;
                    if (SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput1), (void**)&o1)) && o1) {
                        IDXGIOutputDuplication* dup = nullptr;
                        if (SUCCEEDED(o1->DuplicateOutput(dev, &dup)) && dup) {
                            this->dup = dup;
                            matched = true;
                        }
                        o1->Release();
                    }
                }
            }
            out->Release();
        }
        ad->Release();
        if (!matched || !dup) { ReleaseAll(); return false; }
        D3D11_TEXTURE2D_DESC td;
        ZeroMemory(&td, sizeof(td));
        td.Width = (UINT)vw;
        td.Height = (UINT)vh;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging)) || !staging) {
            ReleaseAll();
            return false;
        }
        w = vw; h = vh; ox = vx; oy = vy;
        usable = true;
        return true;
    }

    bool Grab(cv::Mat& rgb, bool& reused) {
        reused = false;
        if (!usable) return false;
        if (gbNoDxgi()) { usable = false; return false; }
        DXGI_OUTDUPL_FRAME_INFO info;
        ZeroMemory(&info, sizeof(info));
        IDXGIResource* res = nullptr;
        
        HRESULT hr = dup->AcquireNextFrame(0, &info, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            if (!last.empty()) { rgb = last; reused = true; return true; }
            return false;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
            lost = true;
            ReleaseAll();
            return false;
        }
        if (FAILED(hr) || !res) return false;
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex) {
            ctx->CopyResource(staging, tex);       
            tex->Release();
        }
        res->Release();
        bool ok = false;
        D3D11_MAPPED_SUBRESOURCE m;
        ZeroMemory(&m, sizeof(m));
        if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
            
            cv::Mat view(h, w, CV_8UC4, m.pData, (size_t)m.RowPitch);
            cv::cvtColor(view, rgb, cv::COLOR_BGRA2RGB);
            ctx->Unmap(staging, 0);
            ok = true;
        }
        dup->ReleaseFrame();
        if (ok) {
            last = rgb;                            
            everWorked = true;
        }
        return ok;
    }
};

DxgiCapturer& DxgiCap() {
    static DxgiCapturer c;
    
    if (!c.tried || c.lost) {
        c.tried = true;
        c.lost = false;
        c.ReleaseAll();
        if (!gbNoDxgi()) {
            bool ok = c.Init();
            static bool logged = false;
            if (!logged) {
                logged = true;
                if (ok) fprintf(stderr, "[vision] capture: DXGI 桌面复制可用（显卡抓屏）\n");
                else fprintf(stderr, "[vision] capture: DXGI 不可用 → 回退 GDI BitBlt\n");
            }
        }
    }
    return c;
}

enum class CapMode { DXGI, GDI };
CapMode g_capMode = CapMode::GDI;
bool    g_capDecided = false;
int     g_dxgiFails = 0;               
int     g_dxgiFresh = 0;               
long long g_dxgiFreshSum = 0;          
long long g_gdiBaseMs = -1;            

static bool GdiCapture(cv::Mat& rgb, int& ox, int& oy) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) return false;

    HDC screen = GetDC(NULL);
    if (!screen) return false;
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, vw, vh);
    if (!mem || !bmp) {
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        ReleaseDC(NULL, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    
    BOOL ok = BitBlt(mem, 0, 0, vw, vh, screen, vx, vy, SRCCOPY | CAPTUREBLT);

    BITMAPINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = vw;
    bi.bmiHeader.biHeight = -vh;          
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    cv::Mat bgra(vh, vw, CV_8UC4);
    int got = 0;
    if (ok) got = GetDIBits(mem, bmp, 0, (UINT)vh, bgra.data, &bi, DIB_RGB_COLORS);

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
    if (!ok || got == 0) return false;

    cv::cvtColor(bgra, rgb, cv::COLOR_BGRA2RGB);
    ox = vx; oy = vy;
    screenOx = vx; screenOy = vy;
    return true;
}

void CapSelect() {
    if (g_capDecided) return;
    g_capDecided = true;
    char v[8] = {0};
    // CPU-only by default (matches the 10-04 assistant build: GDI BitBlt,
    // no GPU/DXGI dependency). GB_FORCE_CAPTURE=dxgi still opts into the
    // DXGI desktop-duplication path for testing.
    bool forceGdi = true, forceDxgi = false;
    if (GetEnvironmentVariableA("GB_FORCE_CAPTURE", v, sizeof(v)) > 0) {
        if (_stricmp(v, "gdi") == 0) forceGdi = true;
        else if (_stricmp(v, "dxgi") == 0) forceDxgi = true;
    }
    if (forceGdi) {
        g_capMode = CapMode::GDI;
        fprintf(stderr, "[vision] capture: 纯 CPU 抓屏（GDI BitBlt）—— 默认全 CPU（与 10-04 助手版一致）\n");
        return;
    }
    if (!forceDxgi && !DxgiCap().usable) {
        g_capMode = CapMode::GDI;
        fprintf(stderr, "[vision] capture: 纯 CPU 抓屏（GDI BitBlt）—— DXGI 不可用"
                        "（多屏拼接 / RDP / 无显卡驱动 / 被独占拒绝）\n");
        return;
    }
    g_capMode = CapMode::DXGI;
    fprintf(stderr, "[vision] capture: 显卡抓屏（DXGI 桌面复制）—— 将用真机数据持续校验它是否真比 CPU 快\n");
}

void DxgiPerfSample(bool reused, bool firstFresh, long long ms) {
    if (g_capMode != CapMode::DXGI) return;
    if (reused || firstFresh) return;      
    g_dxgiFresh++;
    g_dxgiFreshSum += ms;
    if (g_dxgiFresh == 4 && g_gdiBaseMs < 0) {
        
        cv::Mat t; int tx = 0, ty = 0; long long b = -1;
        for (int i = 0; i < 2; ++i) {
            long long t0 = nowMs();
            if (GdiCapture(t, tx, ty)) { long long d = nowMs() - t0; if (b < 0 || d < b) b = d; }
        }
        g_gdiBaseMs = b;
        if (b > 0)
            fprintf(stderr, "[vision] capture: 纯 CPU 基准 %.1f ms/帧（同一时刻实测）\n", (double)b);
    }
    if (g_dxgiFresh >= 12 && g_gdiBaseMs > 0) {
        double avg = (double)g_dxgiFreshSum / (double)g_dxgiFresh;
        if (avg > (double)g_gdiBaseMs * 0.9) {
            g_capMode = CapMode::GDI;
            fprintf(stderr, "[vision] capture: 实测显卡抓屏 %.1f ms/帧 不优于纯 CPU %.1f ms/帧"
                            " → 永久切换为全 CPU\n", avg, (double)g_gdiBaseMs);
        }
    }
}

}  

bool captureScreen(cv::Mat& rgb, int& ox, int& oy) {
    setDpiAware();
    const bool perf = getenv("GB_VISION_PERF") != nullptr;
    const long long t0 = perf ? nowMs() : 0;

    CapSelect();

    if (g_capMode == CapMode::DXGI) {
        DxgiCapturer& cap = DxgiCap();
        bool reused = false;
        const bool firstFresh = !cap.everWorked;   
        const long long t1 = nowMs();
        if (cap.Grab(rgb, reused)) {
            g_dxgiFails = 0;
            ox = cap.ox;
            oy = cap.oy;
            screenOx = cap.ox;
            screenOy = cap.oy;
            if (perf)
                fprintf(stderr, "[perf] capture mode=dxgi ms=%lld%s\n", nowMs() - t0,
                        reused ? " (desktop unchanged, reused)" : "");
            DxgiPerfSample(reused, firstFresh, nowMs() - t1);
            return true;
        }
        
        if (++g_dxgiFails >= 3) {
            g_capMode = CapMode::GDI;
            fprintf(stderr, "[vision] capture: 显卡抓屏连续 %d 帧失败 → 永久切换为全 CPU（GDI BitBlt）\n",
                    g_dxgiFails);
        }
    }

    if (GdiCapture(rgb, ox, oy)) {
        if (perf) fprintf(stderr, "[perf] capture mode=gdi ms=%lld\n", nowMs() - t0);
        return true;
    }
    return false;
}

// ★ 2026-10-18 (User: "The recognition speed will be faster, currently it is a little slower" + "Reading per beat is faster"):
//   The stable connection only cares about a small pixel of the "framed area" for each shot, but the old path BitBlts the entire virtual screen for every shot.
//   (32-bit capture of 1920×1080 + full-screen BGRA→RGB conversion) and then crop to the region - each shot takes more than ten milliseconds.
//   Here, press region to directly grab that piece (at 400×400, the capture/conversion amount is about 1/13 of the full screen).
//   Only use CPU (GDI) to capture screen: DXGI branch already has the whole frame multiplexing, but it will be slower if it is used; it will return if it crosses the boundary or fails to capture.
//   false, the upper layer will fall back to full screen capture without changing the behavior.
bool captureScreenRect(cv::Mat& rgb, int& ox, int& oy, int x, int y, int w, int h) {
    setDpiAware();
    if (w <= 0 || h <= 0) return false;

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) return false;
    if (x < vx || y < vy || x + w > vx + vw || y + h > vy + vh) return false;

    const bool perf = getenv("GB_VISION_PERF") != nullptr;
    const long long t0 = perf ? nowMs() : 0;

    HDC screen = GetDC(NULL);
    if (!screen) return false;
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    if (!mem || !bmp) {
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        ReleaseDC(NULL, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, x, y, SRCCOPY | CAPTUREBLT);

    BITMAPINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;          
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    cv::Mat bgra(h, w, CV_8UC4);
    int got = 0;
    if (ok) got = GetDIBits(mem, bmp, 0, (UINT)h, bgra.data, &bi, DIB_RGB_COLORS);

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
    if (!ok || got == 0) return false;

    cv::cvtColor(bgra, rgb, cv::COLOR_BGRA2RGB);
    ox = x; oy = y;
    screenOx = x; screenOy = y;
    if (perf) fprintf(stderr, "[perf] capture mode=gdi-rect %dx%d ms=%lld\n",
                      w, h, nowMs() - t0);
    return true;
}

namespace {

struct Cluster { double mean; double len; double lo; double hi; };

std::vector<Cluster> clusterSegments(const std::vector<double>& vals, double tol) {
    std::vector<Cluster> out;
    if (vals.empty()) return out;
    std::vector<double> v = vals;
    std::sort(v.begin(), v.end());
    std::vector<double> cur{v[0]};
    for (size_t i = 1; i < v.size(); ++i) {
        if (v[i] - cur.back() <= tol) cur.push_back(v[i]);
        else {
            out.push_back({mean(cur), 0.0, 0.0, 0.0});
            cur.assign(1, v[i]);
        }
    }
    out.push_back({mean(cur), 0.0, 0.0, 0.0});
    return out;
}

std::vector<Cluster> weightedClusters(std::vector<double> vals, std::vector<double> lens,
                                      std::vector<std::pair<double, double>> exts, double tol) {
    std::vector<Cluster> out;
    if (vals.empty()) return out;
    std::vector<int> order = argsort(vals);
    std::vector<double> curV{vals[order[0]]}, curL{lens[order[0]]};
    std::vector<std::pair<double, double>> curE{exts[order[0]]};
    for (size_t k = 1; k < order.size(); ++k) {
        int i = order[k];
        if (vals[i] - curV.back() <= tol) {
            curV.push_back(vals[i]);
            curL.push_back(lens[i]);
            curE.push_back(exts[i]);
        } else {
            double lo = curE[0].first, hi = curE[0].second, lenSum = 0;
            for (auto& e : curE) { lo = std::min(lo, e.first); hi = std::max(hi, e.second); }
            for (double l : curL) lenSum += l;
            out.push_back({mean(curV), lenSum, lo, hi});
            curV.assign(1, vals[i]);
            curL.assign(1, lens[i]);
            curE.assign(1, exts[i]);
        }
    }
    {
        double lo = curE[0].first, hi = curE[0].second, lenSum = 0;
        for (auto& e : curE) { lo = std::min(lo, e.first); hi = std::max(hi, e.second); }
        for (double l : curL) lenSum += l;
        out.push_back({mean(curV), lenSum, lo, hi});
    }
    return out;
}

cv::Mat cannyScreen(const cv::Mat& gray, double ratio = 0.40) {
    cv::Mat g, gx, gy;
    cv::GaussianBlur(gray, g, cv::Size(3, 3), 0);
    cv::Sobel(g, gx, CV_32F, 1, 0, 3);
    cv::Sobel(g, gy, CV_32F, 0, 1, 3);
    cv::Mat mag;
    cv::add(cv::abs(gx), cv::abs(gy), mag);
    
    std::vector<float> all(mag.total());
    std::copy(mag.ptr<float>(0), mag.ptr<float>(0) + all.size(), all.data());
    double mx = percentileF(all, 99.5);
    if (mx <= 1e-6) return cv::Mat::zeros(gray.size(), CV_8U);

    cv::Mat m8(mag.rows, mag.cols, CV_8U);
    for (int r = 0; r < mag.rows; ++r) {
        const float* sp = mag.ptr<float>(r);
        uint8_t* dp = m8.ptr<uint8_t>(r);
        for (int c = 0; c < mag.cols; ++c) {
            double v = (double)sp[c] / mx * 255.0;
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            dp[c] = (uint8_t)v;          
        }
    }
    double t = cv::threshold(m8, m8, 0, 255, cv::THRESH_BINARY + cv::THRESH_OTSU);
    double hi = t / 255.0 * mx;
    if (hi < 4.0) hi = std::max(8.0, mx * 0.35);
    double lo = std::max(4.0, hi * ratio);
    cv::Mat edges;
    cv::Canny(gray, edges, lo, hi);
    return edges;
}

void collectLinesEdges(const cv::Mat& edges, double minLen, std::vector<Cluster>& hOut,
                       std::vector<Cluster>& vOut, int maxGap = 6, int thresh = 80);

void collectLines(const cv::Mat& gray, double minLen, std::vector<Cluster>& hOut,
                  std::vector<Cluster>& vOut, int maxGap = 6, int thresh = 80) {
    cv::Mat edges = cannyScreen(gray);
    collectLinesEdges(edges, minLen, hOut, vOut, maxGap, thresh);
}

void collectLinesEdges(const cv::Mat& edges, double minLen, std::vector<Cluster>& hOut,
                       std::vector<Cluster>& vOut, int maxGap, int thresh) {
    hOut.clear();
    vOut.clear();
    std::vector<cv::Vec4i> lines;
    cv::HoughLinesP(edges, lines, 1.0, CV_PI / 180.0, thresh, (int)minLen, maxGap);
    if (lines.empty()) return;
    std::vector<double> hV, vV, hL, vL;
    std::vector<std::pair<double, double>> hE, vE;
    for (const cv::Vec4i& s : lines) {
        double x1 = s[0], y1 = s[1], x2 = s[2], y2 = s[3];
        double dx = std::abs(x2 - x1), dy = std::abs(y2 - y1);
        double ln = std::hypot(dx, dy);
        if (dx >= dy) {
            hV.push_back((y1 + y2) / 2.0);
            hL.push_back(ln);
            hE.push_back({std::min(x1, x2), std::max(x1, x2)});
        } else {
            vV.push_back((x1 + x2) / 2.0);
            vL.push_back(ln);
            vE.push_back({std::min(y1, y2), std::max(y1, y2)});
        }
    }
    hOut = weightedClusters(hV, hL, hE, 3.0);
    vOut = weightedClusters(vV, vL, vE, 3.0);
}

struct Family {
    std::vector<double> pos;
    double len = 0;
    double step = 0;
    double score = 0;
    double lo = 0;
    double hi = 0;
};

std::vector<Family> arithmeticCandidates(const std::vector<Cluster>& clusters,
                                         int minCount, double maxStep) {
    std::vector<Family> cands;
    if ((int)clusters.size() < minCount) return cands;
    
    std::vector<double> lens;
    for (auto& c : clusters) lens.push_back(c.len);
    double maxLen = lens.empty() ? 0 : *std::max_element(lens.begin(), lens.end());
    double thrLen = maxLen * 0.15;
    std::vector<Cluster> cand;
    for (auto& c : clusters) if (c.len >= thrLen) cand.push_back(c);
    if ((int)cand.size() < minCount) cand = clusters;

    int n = (int)cand.size();
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n && j < i + 40; ++j) {
            double d = (cand[j].mean - cand[i].mean) / double(j - i);
            if (d < 8.0 || d > maxStep) continue;
            double tol = std::max(2.5, d * 0.06);
            std::vector<double> seq{cand[i].mean, cand[j].mean};
            std::vector<double> tot{cand[i].len, cand[j].len};
            std::vector<Cluster> idx{cand[i], cand[j]};
            double expect = cand[j].mean + d;
            int k = j + 1;
            while (k < n) {
                double df = cand[k].mean - expect;
                if (std::abs(df) <= tol) {
                    seq.push_back(cand[k].mean);
                    tot.push_back(cand[k].len);
                    idx.push_back(cand[k]);
                    expect = cand[k].mean + d;
                } else if (df > tol) {
                    
                    int m = iRound(df / d);
                    if (m >= 1 && std::abs(cand[k].mean - (expect + m * d)) <= tol) {
                        seq.push_back(cand[k].mean);
                        tot.push_back(cand[k].len);
                        idx.push_back(cand[k]);
                        expect = cand[k].mean + d;
                    } else break;
                }
                k++;
            }
            if ((int)seq.size() >= minCount) {
                double ls = 0, los = 1e300, his = -1e300;
                for (double t : tot) ls += t;
                for (auto& c : idx) { los = std::min(los, c.lo); his = std::max(his, c.hi); }
                Family f;
                f.pos = seq;
                f.len = ls / (double)tot.size();
                f.step = d;
                f.score = (double)seq.size() * (ls / (double)tot.size());
                f.lo = los;
                f.hi = his;
                cands.push_back(f);
            }
        }
    }
    std::stable_sort(cands.begin(), cands.end(),
                     [](const Family& a, const Family& b) { return a.score > b.score; });
    return cands;
}

std::vector<Family> findArithmeticFamilies(const std::vector<Cluster>& clusters,
                                           int minCount = 8, double maxStep = 260.0,
                                           int topk = 6) {
    std::vector<Family> fams = arithmeticCandidates(clusters, minCount, maxStep);
    std::vector<Family> out;
    for (auto& f : fams) {
        bool dup = false;
        for (auto& g : out) {
            
            std::vector<double> a, b;
            for (double v : f.pos) a.push_back(npRound(v * 10.0) / 10.0);
            for (double v : g.pos) b.push_back(npRound(v * 10.0) / 10.0);
            std::sort(a.begin(), a.end());
            std::sort(b.begin(), b.end());
            std::vector<double> inter;
            std::set_intersection(a.begin(), a.end(), b.begin(), b.end(),
                                  std::back_inserter(inter));
            size_t mn = std::min(a.size(), b.size());
            if (!mn && inter.empty()) { dup = true; break; }
            if ((double)inter.size() >= 0.7 * (double)mn) { dup = true; break; }
        }
        if (!dup) out.push_back(f);
        if ((int)out.size() >= topk) break;
    }
    return out;
}

bool subsampleFamily(const Family& fam, int m, Family& out) {
    if (m <= 1) { out = fam; return true; }
    Family f;
    for (size_t i = 0; i < fam.pos.size(); i += m) f.pos.push_back(fam.pos[i]);
    if (f.pos.size() < 6) return false;
    f.step = fam.step * m;
    f.len = fam.len;
    f.lo = fam.lo;
    f.hi = fam.hi;
    out = f;
    return true;
}

struct BoardCand {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    double step = 0;
    std::vector<double> vx, hy;
    double score = 0;
    int size = 0;
    double scale = 1.0;
};

bool pairOnce(const Family& hy, const Family& vx, int gw, int gh, double sc,
              BoardCand& out) {
    double dx = vx.step, dy = hy.step;
    if (dx <= 0 || dy <= 0) return false;
    if (std::abs(dx - dy) / std::max(dx, dy) > 0.12) return false;   
    double x0 = *std::min_element(vx.pos.begin(), vx.pos.end());
    double x1 = *std::max_element(vx.pos.begin(), vx.pos.end());
    double y0 = *std::min_element(hy.pos.begin(), hy.pos.end());
    double y1 = *std::max_element(hy.pos.begin(), hy.pos.end());
    
    if (hy.hi > hy.lo && vx.hi > vx.lo) {
        double interX = std::min(x1, hy.hi) - std::max(x0, hy.lo);
        double interY = std::min(y1, vx.hi) - std::max(y0, vx.lo);
        if (interX < 0.35 * std::min(x1 - x0, hy.hi - hy.lo)) return false;
        if (interY < 0.35 * std::min(y1 - y0, vx.hi - vx.lo)) return false;
    }
    double area = std::max(1.0, (x1 - x0) * (y1 - y0));
    if (area < 0.008 * gw * gh || area > 0.98 * gw * gh) return false;
    double gshort = std::min(gw, gh);
    int n = (int)vx.pos.size() + (int)hy.pos.size();
    double relLen = (vx.len + hy.len) * 0.5 / std::max(1.0, gshort);
    out.x0 = x0 / sc; out.y0 = y0 / sc; out.x1 = x1 / sc; out.y1 = y1 / sc;
    out.step = (dx + dy) * 0.5 / sc;
    out.vx.resize(vx.pos.size());
    for (size_t i = 0; i < vx.pos.size(); ++i) out.vx[i] = vx.pos[i] / sc;
    out.hy.resize(hy.pos.size());
    for (size_t i = 0; i < hy.pos.size(); ++i) out.hy[i] = hy.pos[i] / sc;
    out.score = n * 100.0 + relLen * 60.0;
    out.size = iRound(std::max(vx.pos.size(), hy.pos.size()));
    out.scale = sc;
    return true;
}

bool pairFamilies(const Family& hy, const Family& vx, int gw, int gh, double sc,
                  BoardCand& best) {
    double dx0 = vx.step, dy0 = hy.step;
    if (dx0 <= 0 || dy0 <= 0) return false;
    double ratio = dx0 / dy0;
    bool have = false;
    for (int who = 0; who < 3; ++who) {
        Family hy2 = hy, vx2 = vx;
        if (who == 1) {   
            int m = dy0 > dx0 ? iRound(dy0 / dx0) : iRound(ratio);
            if (!(m >= 2 && m <= 4)) continue;
            if (!subsampleFamily(hy, m, hy2)) continue;
        } else if (who == 2) {
            int m = dx0 > dy0 ? iRound(dx0 / dy0) : iRound(1.0 / ratio);
            if (!(m >= 2 && m <= 4)) continue;
            if (!subsampleFamily(vx, m, vx2)) continue;
        }
        BoardCand c;
        if (pairOnce(hy2, vx2, gw, gh, sc, c))
            if (!have || c.score > best.score) { best = c; have = true; }
    }
    return have;
}

double rectOverlapRatio(const BoardCand& a, const BoardCand& b) {
    double ix = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
    double iy = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
    if (ix <= 0 || iy <= 0) return 0.0;
    double inter = ix * iy;
    double smaller = std::min((a.x1 - a.x0) * (a.y1 - a.y0), (b.x1 - b.x0) * (b.y1 - b.y0));
    return smaller > 1e-6 ? inter / smaller : 0.0;
}

int countDistinctBoards(const std::vector<BoardCand>& tops, double scoreRatio = 0.55,
                        double overlap = 0.5) {
    if (tops.empty()) return 0;
    double bestScore = tops[0].score != 0 ? tops[0].score : 1.0;
    std::vector<BoardCand> picked;
    for (auto& c : tops) {
        if (c.score < bestScore * scoreRatio) continue;
        bool dup = false;
        for (auto& p : picked) if (rectOverlapRatio(c, p) >= overlap) { dup = true; break; }
        if (!dup) picked.push_back(c);
    }
    return (int)picked.size();
}

std::vector<BoardCand> findBoardRects(const cv::Mat& gray, int lineCount,
                                      int minLines = 8, int topn = 1,
                                      const std::vector<double>& scales = {1.0, 0.6},
                                      const std::vector<double>& lenRatios = {0.05, 0.10}) {
    int H = gray.rows, W = gray.cols;
    std::vector<BoardCand> cands;
    for (double sc : scales) {
        cv::Mat g;
        if (sc == 1.0) g = gray;
        else {
            int nw = std::max(64, (int)(W * sc)), nh = std::max(64, (int)(H * sc));
            cv::resize(gray, g, cv::Size(nw, nh), 0, 0, cv::INTER_AREA);
        }
        int gw = g.cols, gh = g.rows;
        double gshort = (double)std::min(gw, gh);
        double maxStep = gshort * 0.25;
        
        cv::Mat edges = cannyScreen(g);
        for (double lr : lenRatios) {
            double minLen = std::max(20.0, gshort * lr);
            std::vector<Cluster> hc, vc;
            collectLinesEdges(edges, minLen, hc, vc);
            if (hc.empty() || vc.empty()) continue;
            std::vector<Family> hFams = findArithmeticFamilies(hc, minLines, maxStep);
            std::vector<Family> vFams = findArithmeticFamilies(vc, minLines, maxStep);
            for (auto& hy : hFams)
                for (auto& vx : vFams) {
                    BoardCand c;
                if (pairFamilies(hy, vx, gw, gh, sc, c)) cands.push_back(c);
            }
            
            if (cands.empty() && hc.size() >= 2 && vc.size() >= 2) {
                double h0 = 1e18, h1 = -1e18, v0 = 1e18, v1 = -1e18;
                for (const auto& c : hc) { h0 = std::min(h0, c.mean); h1 = std::max(h1, c.mean); }
                for (const auto& c : vc) { v0 = std::min(v0, c.mean); v1 = std::max(v1, c.mean); }
                double dH = h1 - h0, dW = v1 - v0;
                if (dH > 0 && dW > 0 &&
                    std::abs(dH - dW) / std::max(dH, dW) < 0.18 &&
                    dW / (lineCount - 1) > 6.0) {
                    BoardCand c;
                    c.x0 = v0 / sc; c.x1 = v1 / sc; c.y0 = h0 / sc; c.y1 = h1 / sc;
                    c.step = dW / (lineCount - 1) / sc;
                    c.vx = {v0 / sc, v1 / sc};
                    c.hy = {h0 / sc, h1 / sc};
                    c.size = lineCount;
                    c.scale = sc;
                    c.score = 420.0;    
                    cands.push_back(c);
                }
            }
        }
        
        if (topn == 1 && !cands.empty()) break;
    }
    if (cands.empty()) return {};
    std::stable_sort(cands.begin(), cands.end(),
                     [](const BoardCand& a, const BoardCand& b) { return a.score > b.score; });
    int take = std::max(1, topn);
    if ((int)cands.size() > take) cands.resize(take);
    return cands;
}

struct RefineResult {
    bool ok = false;
    std::vector<double> xLines, yLines;
    double spacing = 0;
    std::string source;
    int ox = 0, oy = 0;
};

static void fullBoardSpans(const std::vector<double>& lines, int want, double step,
                           std::vector<std::pair<double, double>>& out) {
    out.clear();
    if (lines.empty() || want < 3 || step <= 0) return;
    std::vector<double> p = lines;
    std::sort(p.begin(), p.end());
    int m = (int)p.size();
    int miss = want - m;
    if (miss <= 0) {
        
        for (int k = 0; k + want <= m; ++k) out.emplace_back(p[k], p[k + want - 1]);
        return;
    }
    for (int a = 0; a <= miss; ++a) out.emplace_back(p.front() - a * step, p.back() + (miss - a) * step);
}

static double evenness(const std::vector<double>& v) {
    std::vector<double> d = diff(v);
    if (d.empty()) return 0.0;
    double m = mean(d);
    if (m <= 0) return 0.0;
    return std::min(1.0, std::max(0.0, 1.0 - stddev(d) / m));
}

static double coarseAgree(const std::vector<double>& fitted,
                          const std::vector<double>& coarse, double step) {
    if (coarse.empty() || fitted.empty()) return 0.0;
    double tol = std::max(6.0, step * 0.35);
    int hit = 0;
    for (double c : coarse) {
        double best = 1e300;
        for (double f : fitted) best = std::min(best, std::abs(f - c));
        if (best <= tol) hit++;
    }
    return (double)hit / (double)coarse.size();
}

static const double kSquareAspectMin = 0.80;

// ★★ 2026-12-09: **Grid Phase Scoring**. Panel candidates often include "coordinate label zone/panel edge/desktop" into the board.
//   Therefore, the entire grid is offset from half a grid to a full grid (actual measurement in 7BC5: each grid falls in the center of the grid, so the empty points are read as chess pieces).
//   Criterion: When it really falls on the grid line, the orthogonal direction gradient (the light and dark jump on both sides of the line) is much larger than the grid center position;
//   Taking the absolute value ⇒ applies equally to dark disks (the lines are lighter than the background color) and light disks (the lines are darker than the background color).
static double gridLineScore(const cv::Mat& gray, const std::vector<double>& xs,
                            const std::vector<double>& ys) {
    if (xs.size() < 3 || ys.size() < 3 || gray.empty()) return -1e9;
    const int W = gray.cols, H = gray.rows;
    int y0 = std::max(1, (int)std::lround(ys.front()));
    int y1 = std::min(H - 2, (int)std::lround(ys.back()));
    int x0 = std::max(1, (int)std::lround(xs.front()));
    int x1 = std::min(W - 2, (int)std::lround(xs.back()));
    if (y1 <= y0 || x1 <= x0) return -1e9;
    auto vgrad = [&](int x) {
        double s = 0; int n = 0;
        for (int y = y0; y <= y1; y += 3) {
            s += std::fabs((double)gray.at<uint8_t>(y, x - 1) - (double)gray.at<uint8_t>(y, x + 1));
            ++n;
        }
        return n ? s / n : 0.0;
    };
    auto hgrad = [&](int y) {
        double s = 0; int n = 0;
        for (int x = x0; x <= x1; x += 3) {
            s += std::fabs((double)gray.at<uint8_t>(y - 1, x) - (double)gray.at<uint8_t>(y + 1, x));
            ++n;
        }
        return n ? s / n : 0.0;
    };
    double on = 0, mid = 0;
    int no = 0, nm = 0;
    for (size_t i = 0; i < xs.size(); ++i) {
        const int x = (int)std::lround(xs[i]);
        if (x < 2 || x > W - 3) continue;
        on += vgrad(x); ++no;
        if (i + 1 < xs.size()) {
            const int xm = (int)std::lround((xs[i] + xs[i + 1]) * 0.5);
            if (xm >= 2 && xm <= W - 3) { mid += vgrad(xm); ++nm; }
        }
    }
    for (size_t j = 0; j < ys.size(); ++j) {
        const int y = (int)std::lround(ys[j]);
        if (y < 2 || y > H - 3) continue;
        on += hgrad(y); ++no;
        if (j + 1 < ys.size()) {
            const int ym = (int)std::lround((ys[j] + ys[j + 1]) * 0.5);
            if (ym >= 2 && ym <= H - 3) { mid += hgrad(ym); ++nm; }
        }
    }
    if (!no || !nm) return -1e9;
    return on / no - mid / nm;
}

// Only perform phase correction after reading a single frame of the image (the connection is fixed to the screen, so one extra round is a waste)
bool g_gbPhaseFix = false;

// ★★ 2026-12-09: **Dense area prior** (corresponding to "the board area includes areas outside the chessboard"). With analysis panel/text table on the right
//   In the screenshot, the table lines in the panel will be regarded as chessboard lines, and the 15 lines will be stretched to cover the entire picture (D4953 actual measurement: the real board only occupies
//   The left side is 0~290px, but the grid is spread to 380px, and all grids are offset). The grid lines in the checkerboard area are **dense**, while the text area only has
//   Sporadic strokes - first select the largest connected block according to the edge density of the 16px block, and then find the disk within the block.
static bool denseBoardRegion(const cv::Mat& gray, int& x0, int& y0, int& x1, int& y1) {
    const int W = gray.cols, H = gray.rows;
    if (W < 120 || H < 120) return false;
    cv::Mat edges;
    cv::Canny(gray, edges, 60, 160);
    const int bs = std::max(8, std::min(W, H) / 40);
    const int nx = W / bs, ny = H / bs;
    if (nx < 6 || ny < 6) return false;
    std::vector<double> dens((size_t)nx * ny, 0.0);
    for (int by = 0; by < ny; ++by) {
        for (int bx = 0; bx < nx; ++bx) {
            int cnt = 0;
            for (int y = by * bs; y < (by + 1) * bs; ++y)
                for (int x = bx * bs; x < (bx + 1) * bs; ++x)
                    if (edges.at<uint8_t>(y, x)) ++cnt;
            dens[(size_t)by * nx + bx] = (double)cnt / (double)(bs * bs);
        }
    }
    std::vector<double> s = dens;
    std::sort(s.begin(), s.end());
    const double p90 = s[(size_t)(s.size() * 0.90)];
    const double thr = std::max(0.04, p90 * 0.55);
    cv::Mat m(ny, nx, CV_8U);
    m.setTo(0);
    for (int k = 0; k < nx * ny; ++k)
        if (dens[(size_t)k] >= thr) m.at<uint8_t>(k / nx, k % nx) = 1;
    cv::Mat labels, stats, cent;
    const int nlab = cv::connectedComponentsWithStats(m, labels, stats, cent, 8);
    int bestL = -1, bestA = 0;
    for (int i = 1; i < nlab; ++i) {
        const int a = stats.at<int>(i, cv::CC_STAT_AREA);
        if (a > bestA) { bestA = a; bestL = i; }
    }
    if (bestL < 0 || bestA < nx * ny / 25) return false;
    const int bx0 = stats.at<int>(bestL, cv::CC_STAT_LEFT);
    const int by0 = stats.at<int>(bestL, cv::CC_STAT_TOP);
    const int bw = stats.at<int>(bestL, cv::CC_STAT_WIDTH);
    const int bh = stats.at<int>(bestL, cv::CC_STAT_HEIGHT);
    x0 = std::max(0, bx0 * bs - bs);
    y0 = std::max(0, by0 * bs - bs);
    x1 = std::min(W, (bx0 + bw) * bs + bs);
    y1 = std::min(H, (by0 + bh) * bs + bs);
    // It’s meaningless if it almost takes up the whole picture (it’s the same as looking for a disk directly, but it just takes more time)
    if (getenv("GB_VISION_TRACE"))
        fprintf(stderr, "[trace] dense region (%d,%d)-(%d,%d) of %dx%d area=%.2f\n",
                x0, y0, x1, y1, W, H, (double)(x1 - x0) * (y1 - y0) / ((double)W * H));
    if (x1 - x0 > W * 9 / 10 && y1 - y0 > H * 9 / 10) return false;
    return (x1 - x0 >= 120 && y1 - y0 >= 120);
}

static void relayoutEven(std::vector<double>& v, double s) {
    if (v.size() < 2 || s <= 0) return;
    double c = (v.front() + v.back()) * 0.5;
    double half = (double)(v.size() - 1) * 0.5;
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = c + ((double)i - half) * s;
}

RefineResult refineGrid(const cv::Mat& rgb, const BoardCand& cand, int size) {
    RefineResult out;
    int H = rgb.rows, W = rgb.cols;
    double step = cand.step;
    double pad = step * 1.5;
    int ax0 = std::max(0, (int)(cand.x0 - pad));
    int ay0 = std::max(0, (int)(cand.y0 - pad));
    int ax1 = std::min(W, (int)(cand.x1 + pad));
    int ay1 = std::min(H, (int)(cand.y1 + pad));
    if (ax1 <= ax0 || ay1 <= ay0) return out;
    cv::Mat crop = rgb(cv::Rect(ax0, ay0, ax1 - ax0, ay1 - ay0));
    cv::Mat g;
    cv::cvtColor(crop, g, cv::COLOR_RGB2GRAY);

    std::vector<double> xs, ys;
    bool have = false;
    double spacing = step;
    std::string source = "?";
    const bool trace = getenv("GB_VISION_TRACE") != nullptr;
    if (trace) {
        fprintf(stderr, "[trace] refineGrid cand vx=%d hy=%d size=%d step=%.3f "
                        "x0=%.1f x1=%.1f y0=%.1f y1=%.1f cropwin=(%d,%d)-(%d,%d)\n",
                (int)cand.vx.size(), (int)cand.hy.size(), cand.size, step,
                cand.x0, cand.x1, cand.y0, cand.y1, ax0, ay0, ax1, ay1);
    }
    
    try {
        Geometry bg = locateBoard(crop, size);
        if (trace) {
            fprintf(stderr, "[trace] refineGrid crop=%dx%d at(%d,%d) step=%.2f locateBoard x=%d y=%d conf=%.3f src=%s\n",
                    crop.cols, crop.rows, ax0, ay0, step,
                    (int)bg.x_lines.size(), (int)bg.y_lines.size(), bg.confidence, bg.source.c_str());
        }
        if ((int)bg.x_lines.size() == size && (int)bg.y_lines.size() == size) {
            xs = bg.x_lines;
            ys = bg.y_lines;
            spacing = bg.spacing();
            source = "projection";
            have = true;
        }
    } catch (const std::exception& e) {
        if (trace) fprintf(stderr, "[trace] locateBoard threw: %s\n", e.what());
    } catch (...) {
        if (trace) fprintf(stderr, "[trace] locateBoard threw (unknown)\n");
    }
    
    if (!have) {
        std::vector<double> hx, hy;
        double res = 0;
        try {
            bool okH = locateGridHough(g, size, hx, hy, res);
            if (trace) fprintf(stderr, "[trace] hough ok=%d x=%d y=%d res=%.3f\n",
                               (int)okH, (int)hx.size(), (int)hy.size(), res);
            if (okH &&
                (int)hx.size() == size && (int)hy.size() == size) {
                xs = hx; ys = hy;
                spacing = size > 1 ? mean(diff(xs)) : spacing;
                source = "hough";
                have = true;
            }
        } catch (const std::exception& e) {
            if (trace) fprintf(stderr, "[trace] hough threw: %s\n", e.what());
        } catch (...) {
            if (trace) fprintf(stderr, "[trace] hough threw (unknown)\n");
        }
    }
    
    if (!have) {
        std::vector<std::pair<double, double>> xsp, ysp;
        fullBoardSpans(cand.vx, size, step, xsp);
        fullBoardSpans(cand.hy, size, step, ysp);
        double padG = step * 0.6;
        if (padG < step * 0.6) padG = step * 0.6;
        const int budget = 36;      
        double bestScore = -1.0;
        int tried = 0;
        for (auto& sx : xsp) {
            for (auto& sy : ysp) {
                if (++tried > budget) break;
                
                double edge = step * 0.5;
                if (sx.first < edge || sy.first < edge ||
                    sx.second > W - 1 - edge || sy.second > H - 1 - edge) continue;
                int wx0 = std::max(0, (int)std::floor(sx.first - padG));
                int wy0 = std::max(0, (int)std::floor(sy.first - padG));
                int wx1 = std::min(W - 1, (int)std::ceil(sx.second + padG));
                int wy1 = std::min(H - 1, (int)std::ceil(sy.second + padG));
                if (wx1 - wx0 + 1 < size * 4 || wy1 - wy0 + 1 < size * 4) continue;
                for (int lock = 0; lock < 2; ++lock) {
                    Geometry bg;
                    try {
                        bg = geometryFromRect(rgb, wx0, wy0, wx1, wy1, size,
                                              "anchor", lock == 1);
                    } catch (...) { continue; }
                    if ((int)bg.x_lines.size() != size || (int)bg.y_lines.size() != size) continue;
                    double xSpan = bg.x_lines.back() - bg.x_lines.front();
                    double ySpan = bg.y_lines.back() - bg.y_lines.front();
                    if (xSpan <= 0 || ySpan <= 0) continue;
                    double aspect = std::min(xSpan / ySpan, ySpan / xSpan);
                    double regularity = std::min(evenness(bg.x_lines), evenness(bg.y_lines));
                    double extent = std::min(xSpan / std::max(wx1 - wx0, 1),
                                             ySpan / std::max(wy1 - wy0, 1));
                    double agX = coarseAgree(bg.x_lines, cand.vx, step);
                    double agY = coarseAgree(bg.y_lines, cand.hy, step);
                    if (aspect < 0.84 || regularity < 0.42 || agX < 0.70 || agY < 0.70) continue;
                    
                    double score = 0.70 * bg.confidence + 0.20 * regularity + 0.10 * extent
                                 + 0.05 * std::min(agX, agY);
                    if (trace)
                        fprintf(stderr, "[trace]   anchor win=(%d,%d)-(%d,%d)%s aspect=%.3f "
                                        "reg=%.3f ext=%.3f agree=%.2f/%.2f conf=%.3f score=%.3f\n",
                                wx0, wy0, wx1, wy1, lock ? " lock" : "",
                                aspect, regularity, extent, agX, agY, bg.confidence, score);
                    if (score > bestScore) {
                        bestScore = score;
                        
                        xs.resize(bg.x_lines.size());
                        for (size_t i = 0; i < xs.size(); ++i) xs[i] = bg.x_lines[i] - ax0;
                        ys.resize(bg.y_lines.size());
                        for (size_t i = 0; i < ys.size(); ++i) ys[i] = bg.y_lines[i] - ay0;
                        spacing = bg.spacing();
                        source = lock ? "anchor-lock" : "anchor";
                        have = true;
                    }
                }
            }
        }
        if (trace) fprintf(stderr, "[trace] ③ anchor windows=%d bestScore=%.3f\n",
                           tried, bestScore);
    }
    if (!have) {
        if (trace) fprintf(stderr, "[trace] refineGrid FAILED (no %d-line fit)\n", size);
        return out;
    }
    
    if (size > 1 && (int)xs.size() == size && (int)ys.size() == size) {
        double sx = mean(diff(xs));
        double sy = mean(diff(ys));
        if (sx <= 0 || sy <= 0) {
            if (trace) fprintf(stderr, "[trace] refineGrid reject: 步长非正 sx=%.3f sy=%.3f\n", sx, sy);
            return out;
        }
        double aspect = std::min(sx, sy) / std::max(sx, sy);      
        if (aspect < kSquareAspectMin) {
            if (trace)
                fprintf(stderr, "[trace] refineGrid reject: 两轴步长差过大 sx=%.3f sy=%.3f "
                                "aspect=%.3f < %.2f（不是同一个方形棋盘）\n",
                        sx, sy, aspect, kSquareAspectMin);
            return out;
        }
        if (std::fabs(sx - sy) > 0.5) {                          
            double s;
            if (step > 0) {
                bool keepX = std::fabs(sx - step) <= std::fabs(sy - step);
                s = keepX ? sx : sy;
                relayoutEven(keepX ? ys : xs, s);                
                if (trace)
                    fprintf(stderr, "[trace] refineGrid square-snap: sx=%.3f sy=%.3f -> s=%.3f "
                                    "keep=%s relaid=%s\n",
                            sx, sy, s, keepX ? "x" : "y", keepX ? "y" : "x");
            } else {
                s = std::sqrt(sx * sy);                          
                relayoutEven(xs, s);
                relayoutEven(ys, s);
                if (trace)
                    fprintf(stderr, "[trace] refineGrid square-snap(no-step): sx=%.3f sy=%.3f -> s=%.3f both\n",
                            sx, sy, s);
            }
            spacing = s;
            source += "+square";
        } else {
            spacing = (sx + sy) * 0.5;
        }
    }
    out.ok = true;
    out.xLines.resize(xs.size());
    for (size_t i = 0; i < xs.size(); ++i) out.xLines[i] = xs[i] + ax0;
    out.yLines.resize(ys.size());
    for (size_t i = 0; i < ys.size(); ++i) out.yLines[i] = ys[i] + ay0;
    out.spacing = spacing;
    out.source = source;
    out.ox = ax0;
    out.oy = ay0;

    // ★★ 2026-12-09: Grid phase correction (only single frame for image recognition). When the entire grid is offset by half a grid/one grid,
    //   All the grids fall in the center of the grid or outside the board, so it is useless to judge the color accurately. Here, the x/y offset is searched independently within ±1 grid,
    //   Only those that are obviously better (leaving a 1.35× margin) are adopted to avoid changing the originally correct mesh.
    if (g_gbPhaseFix && size > 1 && spacing > 4 && xs.size() == ys.size()) {
        cv::Mat gg;
        cv::cvtColor(crop, gg, cv::COLOR_RGB2GRAY);
        const double p = spacing;
        const double kSh[] = { 0.0, -0.25, 0.25, -0.5, 0.5, -0.75, 0.75, -1.0, 1.0 };
        const double base = gridLineScore(gg, xs, ys);
        double best = base, bx = 0.0, by = 0.0;
        for (double sxv : kSh) {
            for (double syv : kSh) {
                if (sxv == 0.0 && syv == 0.0) continue;
                std::vector<double> tx = xs, ty = ys;
                for (double& v : tx) v += sxv * p;
                for (double& v : ty) v += syv * p;
                if (tx.front() < 2 || ty.front() < 2 ||
                    tx.back() > crop.cols - 3 || ty.back() > crop.rows - 3) continue;
                const double sc = gridLineScore(gg, tx, ty);
                if (sc > best) { best = sc; bx = sxv; by = syv; }
            }
        }
        if (best > base * 1.35 + 2.0 && (bx != 0.0 || by != 0.0)) {
            for (size_t i = 0; i < xs.size(); ++i) {
                out.xLines[i] = xs[i] + bx * p + ax0;
                out.yLines[i] = ys[i] + by * p + ay0;
            }
            source += "+phase";
            out.source = source;
            if (getenv("GB_VISION_TRACE"))
                fprintf(stderr, "[trace] phase-fix base=%.2f best=%.2f shift=(%+.2f,%+.2f)p\n",
                        base, best, bx, by);
        }
    }
    return out;
}

bool searchNear(const cv::Mat& gray, const ScanHint& hint, int size, BoardCand& out,
                double expand = 0.35) {
    int H = gray.rows, W = gray.cols;
    if (hint.w <= 0 || hint.h <= 0) return false;
    double ex = hint.w * expand, ey = hint.h * expand;
    int x0 = std::max(0, (int)(hint.x - ex)), y0 = std::max(0, (int)(hint.y - ey));
    int x1 = std::min(W, (int)(hint.x + hint.w + ex));
    int y1 = std::min(H, (int)(hint.y + hint.h + ey));
    if (x1 - x0 < 40 || y1 - y0 < 40) return false;
    cv::Mat sub = gray(cv::Rect(x0, y0, x1 - x0, y1 - y0));
    std::vector<BoardCand> c = findBoardRects(sub, size);
    if (c.empty()) return false;
    BoardCand cand = c[0];
    cand.x0 += x0; cand.y0 += y0; cand.x1 += x0; cand.y1 += y0;
    for (double& v : cand.vx) v += x0;
    for (double& v : cand.hy) v += y0;
    out = cand;
    return true;
}

void cropBoard(const cv::Mat& rgb, const std::vector<double>& xLines,
               const std::vector<double>& yLines, double spacing,
               cv::Mat& crop, int& ox, int& oy, double padMul = 1.0) {
    int H = rgb.rows, W = rgb.cols;
    double pad = (spacing * 0.6) * padMul;   
    if (pad < spacing * 0.6) pad = spacing * 0.6;          
    int x0 = std::max(0, (int)(xLines.front() - pad));
    int x1 = std::min(W, (int)(xLines.back() + pad) + 1);
    int y0 = std::max(0, (int)(yLines.front() - pad));
    int y1 = std::min(H, (int)(yLines.back() + pad) + 1);
    crop = rgb(cv::Rect(x0, y0, x1 - x0, y1 - y0));
    ox = x0;
    oy = y0;
}

void maskExcluded(cv::Mat& rgb, const std::vector<ExcludeRect>& exclude, int offX, int offY) {
    if (exclude.empty()) return;
    std::vector<double> samples[3];
    for (int r = 0; r < rgb.rows; r += 16)
        for (int c = 0; c < rgb.cols; c += 16) {
            const uint8_t* p = rgb.ptr<uint8_t>(r) + c * 3;
            for (int k = 0; k < 3; ++k) samples[k].push_back((double)p[k]);
        }
    double fill[3] = {128, 128, 128};
    for (int k = 0; k < 3; ++k)
        if (!samples[k].empty()) fill[k] = median(samples[k]);

    for (const ExcludeRect& rr : exclude) {
        int x = rr.x - offX, y = rr.y - offY;
        int w = rr.w, h = rr.h;
        if (w <= 0 || h <= 0) continue;
        int x0 = std::max(0, x), y0 = std::max(0, y);
        int x1 = std::min(rgb.cols, x + w), y1 = std::min(rgb.rows, y + h);
        if (x1 <= x0 || y1 <= y0) continue;
        for (int r = y0; r < y1; ++r) {
            uint8_t* p = rgb.ptr<uint8_t>(r);
            for (int c = x0; c < x1; ++c) {
                p[c * 3 + 0] = (uint8_t)fill[0];
                p[c * 3 + 1] = (uint8_t)fill[1];
                p[c * 3 + 2] = (uint8_t)fill[2];
            }
        }
    }
}

Json diagKV(const std::string& k, const std::string& v) {
    Json j = Json::makeObj();
    j.set(k, Json::makeStr(v));
    return j;
}

Json numD(double v) { return Json::makeNum(v); }

void shiftJsonNum(Json& container, const std::string& key, double d) {
    Json* p = container.findMutable(key);
    if (p && p->type == Json::NUM) {
        if (p->isInt) { p->isInt = false; p->num = (double)p->inum + d; }
        else p->num += d;
    }
}

void shiftJsonArr(Json& container, const std::string& key, double d) {
    Json* p = container.findMutable(key);
    if (!p || p->type != Json::ARR) return;
    for (Json& v : p->arr)
        if (v.type == Json::NUM) {
            if (v.isInt) { v.isInt = false; v.num = (double)v.inum + d; }
            else v.num += d;
        }
}

struct StabGeo {
    std::vector<double> xl, yl;
    double sp = 0.0;
    bool has = false;
    double shiftX = 0.0, shiftY = 0.0;
    int age = 0;

    bool Adopt(std::vector<double>& xLines, std::vector<double>& yLines, double& spacing) {
        if (!has || (int)xLines.size() != (int)xl.size() || (int)yLines.size() != (int)yl.size()) {
            xl = xLines; yl = yLines; sp = spacing; has = true; shiftX = shiftY = 0.0; age = 1;
            return false;
        }
        double sx = 0, sy = 0, ssp = 0;
        for (size_t i = 0; i < xLines.size(); ++i) sx += std::abs(xLines[i] - xl[i]);
        for (size_t i = 0; i < yLines.size(); ++i) sy += std::abs(yLines[i] - yl[i]);
        sx /= xLines.size(); sy /= yLines.size();
        ssp = std::abs(spacing - sp);
        
        const double SMALL = 1.6;                      
        const double BIGPIX = 8.0;                     
        const double BIGSP = std::max(0.6, sp * 0.03); 
        if (sx <= SMALL && sy <= SMALL && ssp <= 0.4) {
            ++age;
            xLines = xl; yLines = yl; spacing = sp;    
            return true;
        }
        if (sx >= BIGPIX || sy >= BIGPIX || ssp >= BIGSP) {
            xl = xLines; yl = yLines; sp = spacing;    
            shiftX = shiftY = 0.0; age = 1;
            return false;
        }
        shiftX += sx; shiftY += sy;
        if (shiftX >= 5.0 || shiftY >= 5.0) {          
            xl = xLines; yl = yLines; sp = spacing;
            shiftX = shiftY = 0.0; age = 1;
            return false;
        }
        xLines = xl; yLines = yl; spacing = sp;        
        return true;
    }
};

// ★ 2026-10-18: The fingerprint cache mentions the file scope - after the new positioning is successful, you must **actively seed**,
//   Otherwise, prevFp is still empty when the stab reuse branch is asked for the first time, and it must be judged that "the window has changed" ⇒ Run one more full-screen positioning,
//   For two-level fusion, you have to wait one more frame before switching to synchronized reading (on a real machine, it takes an extra ~200ms for full search).
static cv::Mat g_boardFp;

static void boardFpStore(const cv::Mat& rgb, const std::vector<double>& xL,
                         const std::vector<double>& yL, double spacing) {
    if (xL.size() < 2 || yL.size() < 2 || spacing <= 0 || rgb.empty()) return;
    int x0 = std::max(0, (int)std::floor(xL.front() - spacing * 0.6));
    int y0 = std::max(0, (int)std::floor(yL.front() - spacing * 0.6));
    int x1 = std::min(rgb.cols - 1, (int)std::ceil(xL.back() + spacing * 0.6));
    int y1 = std::min(rgb.rows - 1, (int)std::ceil(yL.back() + spacing * 0.6));
    if (x1 <= x0 || y1 <= y0) return;
    cv::Mat gw, sm;
    cv::cvtColor(rgb(cv::Rect(x0, y0, x1 - x0, y1 - y0)), gw, cv::COLOR_RGB2GRAY);
    cv::resize(gw, sm, cv::Size(32, 32), 0, 0, cv::INTER_AREA);
    sm.convertTo(sm, CV_32F);
    g_boardFp = sm.clone();
}

static bool boardWindowChanged(const cv::Mat& rgb, const std::vector<double>& xL,
                               const std::vector<double>& yL, double spacing) {
    if (xL.size() < 2 || yL.size() < 2 || spacing <= 0) return true;
    int x0 = std::max(0, (int)std::floor(xL.front() - spacing * 0.6));
    int y0 = std::max(0, (int)std::floor(yL.front() - spacing * 0.6));
    int x1 = std::min(rgb.cols - 1, (int)std::ceil(xL.back() + spacing * 0.6));
    int y1 = std::min(rgb.rows - 1, (int)std::ceil(yL.back() + spacing * 0.6));
    if (x1 <= x0 || y1 <= y0) return true;
    
    cv::Mat gw, sm;
    cv::cvtColor(rgb(cv::Rect(x0, y0, x1 - x0, y1 - y0)), gw, cv::COLOR_RGB2GRAY);
    cv::resize(gw, sm, cv::Size(32, 32), 0, 0, cv::INTER_AREA);
    sm.convertTo(sm, CV_32F);
    double d = 1e9;
    if (!g_boardFp.empty() && g_boardFp.size() == sm.size()) {
        double s = 0;
        const float* a = sm.ptr<float>(0);
        const float* b = g_boardFp.ptr<float>(0);
        int cnt = sm.rows * sm.cols;
        for (int i = 0; i < cnt; ++i) s += std::fabs((double)a[i] - (double)b[i]);
        d = s / (double)cnt;
    }
    g_boardFp = sm.clone();
    
    return d > 2.2;
}

ScanResult scanSub(const cv::Mat& rgbIn, int size, const ScanHint& hint,
                   const std::vector<ExcludeRect>& exclude, bool probe,
                   double offX, double offY, const LockedGeo* locked,
                   const SyncRecogParams* sync, bool forceSync);

ScanResult notFound(double offX, double offY, int multi, const std::string& reason) {
    ScanResult r;
    r.ok = true;
    r.found = false;
    r.ox = offX;
    r.oy = offY;
    r.multiBoard = multi;
    r.diag = diagKV("reason", reason);
    return r;
}

// ★★ 2026-10-19: Rough criterion for reading the sub-result "Does it look like a game of chess" (only used for the bottom-up decision-making of a single frame of image recognition).
//   broken = obviously broken: all empty / only one color / more than 60% of the pieces on the board / black and white difference > 6 / suspect.
//   sane = at least one color, no over limit, no suspect (no black and white balance is required - VC questions can only have one color).
static bool boardLooksBroken(int b, int w, int n, bool suspect) {
    if (suspect) return true;
    if (b + w == 0) return true;
    if (b == 0 || w == 0) return true;
    if (b + w > (int)(n * n * 3 / 5)) return true;
    if (std::abs(b - w) > 6) return true;
    return false;
}
static bool boardLooksSane(int b, int w, int n, bool suspect) {
    if (suspect) return false;
    if (b + w == 0) return false;
    if (b + w > (int)(n * n * 3 / 5)) return false;
    return true;
}
static void countBoard(const cv::Mat& board, int& b, int& w) {
    b = 0; w = 0;
    for (int r = 0; r < board.rows; ++r)
        for (int c = 0; c < board.cols; ++c) {
            const int8_t v = board.at<int8_t>(r, c);
            if (v == (int8_t)BLACK) ++b;
            else if (v == (int8_t)WHITE) ++w;
        }
}

// CNN input of a grid of chess pieces: a square with the intersection point as the center and side length = grid distance, reduced to 24x24 and normalized to 0..1.
// ★ 2026-12-09: The channel order must be BGR - the training samples are from cv2 (BGR), and the runtime crop is RGB.
//   The exchange of R and B on the wooden/golden disk is equivalent to changing to another color, and the model will be conservative as a whole (an empty disk will judge a sunspot).
//   Crossing the boundary is no longer skipped (the grid on the original sideline is directly discarded, which is equivalent to handing the sideline to the pixel reader), and is changed to overall translation.
static cv::Mat stonePatchBgr(const cv::Mat& rgbCrop, double cx, double cy, double spacing) {
    if (rgbCrop.empty() || rgbCrop.type() != CV_8UC3) return cv::Mat();
    const int side = (int)std::lround(spacing);
    if (side < 8 || side > rgbCrop.cols || side > rgbCrop.rows) return cv::Mat();
    int x0 = (int)std::lround(cx - spacing * 0.5);
    int y0 = (int)std::lround(cy - spacing * 0.5);
    x0 = std::max(0, std::min(rgbCrop.cols - side, x0));
    y0 = std::max(0, std::min(rgbCrop.rows - side, y0));
    cv::Mat patch;
    cv::resize(rgbCrop(cv::Rect(x0, y0, side, side)), patch, cv::Size(24, 24), 0, 0, cv::INTER_AREA);
    cv::cvtColor(patch, patch, cv::COLOR_RGB2BGR);
    patch.convertTo(patch, CV_32F, 1.0 / 255.0);
    return patch;
}

// CNN arbiter for the case the pixel readers cannot express: a white stone on a
// white board, or an analysis board painted over the stones. It only runs when the
// pixel result already looks broken, and only takes high-confidence flips, so a
// normal screenshot keeps the cheap path and cannot regress from a coin flip.
static int refineStonesWithCnn(const cv::Mat& crop, const GeoLike& g, cv::Mat& board,
                              float minConf = 0.93f) {
    if (!gb::cnn::ready() || crop.empty() || crop.type() != CV_8UC3) return 0;
    const int n = g.size;
    if ((int)g.x_lines.size() != n || (int)g.y_lines.size() != n || g.spacing < 8.0) return 0;
    int flips = 0;
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const cv::Mat patch = stonePatchBgr(crop, g.x_lines[i], g.y_lines[j], g.spacing);
            if (patch.empty()) continue;
            float conf = 0.f, pEmpty = 0.f;
            const int cls = gb::cnn::stoneClassify(patch, &conf, &pEmpty);
            if (cls < 0 || conf < minConf) continue;
            const int8_t want = (cls == 0) ? (int8_t)EMPTY
                                          : (cls == 1 ? (int8_t)BLACK : (int8_t)WHITE);
            const int8_t cur = board.at<int8_t>(j, i);
            if (cur == want) continue;
            // erasing a stone is the dangerous direction: demand a nearly clean cell
            if (want == EMPTY && pEmpty < std::max(0.90f, minConf)) continue;
            board.at<int8_t>(j, i) = want;
            ++flips;
        }
    }
    return flips;
}

// The "color contrast" of a single chess piece: the brightness difference between the center piece and the four corner backgrounds. The smaller the difference, the black and white of the particle
// The more likely it is that it is a misreading - it will be sorted later to determine which one to turn over first.
static int stoneColorMargin(const cv::Mat& crop, const GeoLike& g, int i, int j) {
    const double sp = g.spacing;
    const double cx = g.x_lines[i], cy = g.y_lines[j];
    static const double sx[4] = { -1, -1, 1, 1 };
    static const double sy[4] = { -1, 1, -1, 1 };
    auto patchMed = [&](double px, double py, double half) {
        std::vector<int> v;
        v.reserve(9);
        static const double off[3] = { -0.6, 0.0, 0.6 };
        for (int a = 0; a < 3; ++a) {
            for (int b = 0; b < 3; ++b) {
                int x = (int)std::lround(px + off[b] * half);
                int y = (int)std::lround(py + off[a] * half);
                x = std::max(0, std::min(crop.cols - 1, x));
                y = std::max(0, std::min(crop.rows - 1, y));
                const uint8_t* q = crop.ptr<uint8_t>(y) + (size_t)x * 3;
                v.push_back((q[0] * 299 + q[1] * 587 + q[2] * 114) / 1000);
            }
        }
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    int ctr[4], bg[4];
    for (int k = 0; k < 4; ++k) {
        ctr[k] = patchMed(cx + sx[k] * 0.155 * sp, cy + sy[k] * 0.155 * sp, 0.075 * sp);
        bg[k] = patchMed(cx + sx[k] * 0.400 * sp, cy + sy[k] * 0.400 * sp, 0.055 * sp);
    }
    std::vector<int> c4(ctr, ctr + 4), b4(bg, bg + 4);
    auto med = [](std::vector<int>& v) {
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    return std::abs(med(b4) - med(c4));
}

// ★ 2026-12-09: **Alternative Numbers** of Gomoku. A game of chess starts with black first, and the N pieces must be
//   ceil(N/2) black + floor(N/2) white - this is a hard fact that has nothing to do with numbers.
//   Read out |Black-White| > 1. The only possibility is that the color has been judged incorrectly (it is not a numerical problem, and one should not rely on numbers to deduce it).
//   color). Here, prioritize the "subject with the weakest contrast" and turn over the ones that most resemble misjudgments to bring the black and white quantity back to
//   Feasible values; on the numerical side, you can always get a complete 1..N match, without having to fill in random numbers based on "nearest to the center".
//   If the flipping range exceeds 1/5, it means that the color of the whole plate is wrong (white background and white pieces), so no repairs are made, and CNN will take the lead.
static int repairParity(cv::Mat& board, const cv::Mat& crop, const GeoLike& g, Json& diag) {
    const int n = board.rows;
    if (crop.empty() || crop.type() != CV_8UC3 || (int)g.x_lines.size() != n ||
        (int)g.y_lines.size() != n) return 0;
    std::vector<std::pair<int, int>> black, white;   // (margin, idx)
    black.reserve(256); white.reserve(256);
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const int8_t v = board.at<int8_t>(j, i);
            if (v == (int8_t)EMPTY) continue;
            const int m = stoneColorMargin(crop, g, i, j);
            if (v == (int8_t)BLACK) black.push_back({ m, j * n + i });
            else white.push_back({ m, j * n + i });
        }
    }
    const int nb = (int)black.size(), nw = (int)white.size();
    const int N = nb + nw;
    if (N < 4) return 0;
    const int targetB = (N + 1) / 2;
    const int need = nb - targetB;                 // >0 is judged black, <0 is judged white
    if (need == 0) return 0;
    if (std::abs(need) > std::max(2, N / 5)) {
        diag.set("parity_skip", Json::makeInt(need));
        return 0;
    }
    std::vector<std::pair<int, int>>& from = (need > 0) ? black : white;
    const int8_t to = (need > 0) ? (int8_t)WHITE : (int8_t)BLACK;
    std::sort(from.begin(), from.end());           // The one with the least contrast (most suspicious) is at the front
    const int k = std::abs(need);
    for (int t = 0; t < k && t < (int)from.size(); ++t)
        board.at<int8_t>(from[t].second / n, from[t].second % n) = to;
    diag.set("parity_fix", Json::makeInt(need));
    diag.set("parity_before", Json::makeInt(nb));
    return k;
}

// ★★ 2026-12-09 (User caliber: Picture recognition, dynamic adjustment of parameters for each picture, quality first, it doesn’t matter if it’s slower):
//   If "black and white do not alternate" (|B-W|>1) is read in a single frame of a picture, it means that the color correction is wrong. Now do a **candidate search**:
//   Multiple sets of thresholds + local contrast + grid line occlusion, a total of 8 candidates, selected based on "odd and even feasible + reasonable sub-number".
//   The connection stability does not enter here (still a single fast read), so the frame rate is not affected.
static bool rescueReadBoard(const cv::Mat& crop, const GeoLike& g,
                            const SyncRecogParams& base, cv::Mat& board, Json& diag) {
    const int n = g.size;
    int b0 = 0, w0 = 0;
    countBoard(board, b0, w0);
    if (b0 + w0 > 0 && std::abs(b0 - w0) <= 1) return false;   // Already reasonable, don’t move

    struct Cand { cv::Mat b; Json d; std::string tag; int nb, nw; };
    std::vector<Cand> cands;
    cands.reserve(10);
    auto add = [&](const cv::Mat& bd, const Json& dj, const char* tag) {
        int nb = 0, nw = 0;
        countBoard(bd, nb, nw);
        if (nb + nw == 0) return;
        if (nb + nw > n * n * 3 / 5) return;
        cands.push_back({ bd.clone(), dj, std::string(tag), nb, nw });
    };
    add(board, diag, "current");

    SyncRecogParams q;
    const int wp = std::max(8, base.whitePercent);
    const int bp = std::max(8, base.blackPercent);
    const struct { const char* tag; int dWp, dBp, dWo; } sweep[] = {
        { "sync-wp13", -13, 0, 0 },
        { "sync-wp20", -20, 0, 0 },
        { "sync-bp8", 0, -8, 0 },
        { "sync-wo30", 0, 0, -30 },
        { "sync-wp13bp8", -13, -8, 0 },
        { "sync-wp20bp8", -20, -8, 0 },
    };
    for (const auto& s : sweep) {
        q = base;
        q.whitePercent = std::max(8, wp + s.dWp);
        q.blackPercent = std::max(8, bp + s.dBp);
        q.whiteOffset = std::max(20, base.whiteOffset + s.dWo);
        cv::Mat bd; Json dj;
        readStonesSync(crop, g, q, bd, dj, false);
        add(bd, dj, s.tag);
    }
    { cv::Mat bd; Json dj; readStonesLocal(crop, g, bd, dj); add(bd, dj, "local"); }
    { cv::Mat bd; Json dj; readStonesOcclusion(crop, g, bd, dj, base); add(bd, dj, "occl"); }
    { cv::Mat bd; Json dj; readStonesAdaptive(crop, g, bd, dj); add(bd, dj, "adapt"); }
    // ★ 2026-12-09: **Native preset** of upstream `RecognitionThresholds.cs` (Background/Foreground/
    //   Tygem mode): black ratio 37, white ratio 30, white cast 112 (Tygem 80). We always only have the default
    //   33/33/96/96 is a set, and the native caliber is also considered as a candidate.
    {
        SyncRecogParams np;
        np.blackPercent = 37;
        np.whitePercent = 30;
        np.blackOffset = 96;
        np.whiteOffset = 112;
        np.grayOffset = 50;
        cv::Mat bd; Json dj;
        readStonesSync(crop, g, np, bd, dj, false);
        add(bd, dj, "sync-native");
    }

    int best = -1;
    long bestScore = -1;
    std::string candDbg;
    for (int i = 0; i < (int)cands.size(); ++i) {
        const int par = std::abs(cands[i].nb - cands[i].nw);
        if (!candDbg.empty()) candDbg += ";";
        candDbg += cands[i].tag + ":" + std::to_string(cands[i].nb) + "/" +
                   std::to_string(cands[i].nw);
        if (par > 1) continue;                          // Gomoku hard constraint: alternation
        const int total = cands[i].nb + cands[i].nw;
        // The more subtitles, the more credible (image recognition seeks to read the entire plate); the candidates with the same score remain at the top (stable, less tossing)
        const long sc = (long)std::min(total, 110) * 10 - i;
        if (sc > bestScore) { bestScore = sc; best = i; }
    }
    diag.set("rescue_cands", Json::makeStr(candDbg.c_str()));
    diag.set("rescue_pick", Json::makeInt(best));
    if (best < 0) {                                     // No candidate satisfies the alternation: the one with the largest number of children is replaced by repairParity
        //   Note: I tried changing it to "take the closest odd and even number", which resulted in a net loss of 148 samples (5D7EF4 18/17 → 6/0,
        //   A5ED23 Normal → 15/0) - Candidates for low parity are often "only a few grains" collapsed readings.
        long bestT = -1;
        for (int i = 0; i < (int)cands.size(); ++i) {
            const int total = cands[i].nb + cands[i].nw;
            if (total > bestT) { bestT = total; best = i; }
        }
        if (best < 0) return false;
    }
    if (best == 0) return false;                        // The current results are the best
    const Cand& c = cands[best];    const int parNow = std::abs(b0 - w0), parNew = std::abs(c.nb - c.nw);
    const int totNow = b0 + w0, totNew = c.nb + c.nw;
    const bool better = (parNew < parNow) || (parNew <= parNow && totNew > totNow + 2);
    if (!better) return false;
    const int prevB = b0, prevW = w0;
    board = c.b.clone();
    diag = c.d;
    diag.set("rescue", Json::makeStr(c.tag.c_str()));
    diag.set("rescue_b", Json::makeInt(c.nb));
    diag.set("rescue_w", Json::makeInt(c.nw));
    diag.set("prev_black", Json::makeInt(prevB));
    diag.set("prev_white", Json::makeInt(prevW));
    return true;
}

// ★ 2026-10-19: The entire row/column of 15 cells **with the same color** (and not empty) is impossible in Gomoku (the game ends with five in a row)——
//   If it appears, it means that this edge falls **outside** of the chessboard (the UI of the screenshot is blank/the desktop background is regarded as the 15th line),
//   In other words, "the entire grid is misaligned by one grid." Returns the direction to be translated (unit = one grid).
static bool uniformEdgeShift(const cv::Mat& b, int& dx, int& dy) {
    const int n = b.rows;
    if (n < 5) return false;
    auto rowSame = [&](int r) {
        const int8_t v0 = b.at<int8_t>(r, 0);
        if (v0 == (int8_t)EMPTY) return false;
        for (int c = 1; c < n; ++c) if (b.at<int8_t>(r, c) != v0) return false;
        return true;
    };
    auto colSame = [&](int c) {
        const int8_t v0 = b.at<int8_t>(0, c);
        if (v0 == (int8_t)EMPTY) return false;
        for (int r = 1; r < n; ++r) if (b.at<int8_t>(r, c) != v0) return false;
        return true;
    };
    dx = 0; dy = 0;
    if (rowSame(n - 1)) { dy = -1; return true; }
    if (rowSame(0)) { dy = 1; return true; }
    if (colSame(n - 1)) { dx = -1; return true; }
    if (colSame(0)) { dx = 1; return true; }
    return false;
}


// ── Long-term evidence positioning correction (ported _line_evidence / _axis_score / _refine of "Screenshot Synchronization Tool")──
// Just do one thing: **Translate the entire** grid to align it. The threshold does not change, the reading does not change, and the spacing within the line does not change, so the worst result is
// It's just "shifted but worse" - using scoring as a gate, it won't move unless the score increases by 15%, and the risk of return is controllable.
// Key points of the criteria (copy its ideas): online strength vs. the midpoint strength of two lines, contrast, online coverage coverage,
// Whether the first and last lines have a virtual border; and the most critical extra - if there is a stronger line outside the outermost grid, it means that the overall
// It's one grid off (42BF's "grid off one grid to the left" is captured by this).
static double axisScore1D(const std::vector<float>& prof, double start, double step, int count) {
    const int n = (int)prof.size();
    if (n < 8 || count < 5 || step < 3) return 0.0;
    auto peak = [&](double p) {
        const int at = (int)std::lround(p);
        float m = 0.f;
        bool any = false;
        for (int k = -2; k <= 2; ++k) {
            const int idx = std::min(std::max(at + k, 0), n - 1);
            m = any ? std::max(m, prof[idx]) : prof[idx];
            any = true;
        }
        return m;
    };
    std::vector<float> s((size_t)count);
    for (int i = 0; i < count; ++i) s[(size_t)i] = peak(start + step * i);
    std::vector<float> mid;
    mid.reserve((size_t)count);
    for (int i = 0; i + 1 < count; ++i) mid.push_back(peak(start + step * (i + 0.5)));
    if (mid.size() < 4) return 0.0;
    std::nth_element(mid.begin(), mid.begin() + mid.size() / 2, mid.end());
    const double base = mid[mid.size() / 2];
    std::vector<float> inner(s.begin(), s.end() - 1);
    std::nth_element(inner.begin(), inner.begin() + inner.size() / 2, inner.end());
    const double contrast = inner[inner.size() / 2] - base;
    if (contrast < 1.6) return 0.0;
    const double thr = base + std::max(1.0, 0.32 * contrast);
    int cov = 0;
    for (float v : inner) if (v > thr) ++cov;
    const double coverage = (double)cov / (double)inner.size();
    if (coverage < 0.75) return 0.0;
    const double b0 = std::min(1.0, std::max(0.0, (s.front() - base) / contrast));
    const double b1 = std::min(1.0, std::max(0.0, (s.back() - base) / contrast));
    if (start > 3 && b0 < 0.19) return 0.0;                       // There is still space on the outside, but the first line is weak
    const double last = start + step * (count - 1);
    if (last < n - 4 && b1 < 0.19) return 0.0;
    const double weak = base + 0.5 * contrast;                    // "The outside line is very weak" for a relative caliber
    if (s.front() < weak && peak(start - step) > base + 0.65 * contrast) return 0.0;   // ★ extra
    if (s.back() < weak && peak(last + step) > base + 0.65 * contrast) return 0.0;     // ★ extra
    return contrast * coverage * (0.75 + 0.25 * (b0 + b1) * 0.5);
}

static void refineAxisByEvidence(const std::vector<float>& prof, double step, int count,
                                 std::vector<double>& lines, const char* tag, Json* diag) {
    if ((int)lines.size() != count || count < 5) return;
    const double cur = axisScore1D(prof, lines.front(), step, count);
    double bestScore = cur, bestDelta = 0.0;
    const double cands[4] = { -step, -0.5 * step, 0.5 * step, step };
    for (double d : cands) {
        const double s0 = lines.front() + d;
        const double sN = s0 + step * (count - 1);
        if (s0 < 2 || sN > (double)prof.size() - 3) continue;     // It must still be within the image after translation
        const double sc = axisScore1D(prof, s0, step, count);
        if (sc > bestScore) { bestScore = sc; bestDelta = d; }
    }
    // Only move when "significantly better": 15% is a relative quantity and has nothing to do with the absolute scale of the fraction.
    if (bestDelta != 0.0 && bestScore > std::max(cur * 1.15, 0.0)) {
        for (auto& v : lines) v += bestDelta;
        if (diag) {
            Json o = Json::makeObj();
            o.set("axis", Json::makeStr(tag));
            o.set("delta", Json::makeNum(bestDelta));
            o.set("from", Json::makeNum(cur));
            o.set("to", Json::makeNum(bestScore));
            diag->set(tag[0] == 'x' ? "grid_fix_x" : "grid_fix_y", o);
        }
    }
}

static void refineGridByEvidence(const cv::Mat& img, double spacing, int count,
                                 std::vector<double>& xs, std::vector<double>& ys, Json* diag) {
    if (img.empty() || spacing < 6 || count < 5) return;
    cv::Mat gray;
    if (img.channels() == 3) cv::cvtColor(img, gray, cv::COLOR_RGB2GRAY);
    else gray = img;
    cv::Mat gx, gy;
    cv::Sobel(gray, gx, CV_32F, 1, 0, 3);
    cv::Sobel(gray, gy, CV_32F, 0, 1, 3);
    cv::Mat ax, ay;
    ax = cv::abs(gx);
    ay = cv::abs(gy);
    // Long-range continuous: do box filtering along the direction of the line (vertical line 1×19, horizontal line 13×1), and then press it into a one-dimensional profile.
    cv::Mat bx, by;
    cv::boxFilter(ax, bx, CV_32F, cv::Size(1, 19));
    cv::boxFilter(ay, by, CV_32F, cv::Size(13, 1));
    cv::Mat pxc, pyc;
    cv::reduce(bx, pxc, 0, cv::REDUCE_SUM);      // 1×W: Vertical bar evidence for each column
    cv::reduce(by, pyc, 1, cv::REDUCE_SUM);      // H×1: horizontal line evidence for each row
    std::vector<float> px((size_t)pxc.cols), py((size_t)pyc.rows);
    for (int i = 0; i < pxc.cols; ++i) px[(size_t)i] = pxc.at<float>(0, i);
    for (int i = 0; i < pyc.rows; ++i) py[(size_t)i] = pyc.at<float>(i, 0);
    if ((int)xs.size() == count) {
        const double stepx = (xs.back() - xs.front()) / (count - 1);
        refineAxisByEvidence(px, stepx, count, xs, "x", diag);
    }
    if ((int)ys.size() == count) {
        const double stepy = (ys.back() - ys.front()) / (count - 1);
        refineAxisByEvidence(py, stepy, count, ys, "y", diag);
    }
}

ScanResult finishWithGeometry(const cv::Mat& masked, int size,
                              const std::vector<double>& xL,
                              const std::vector<double>& yL,
                              double spacing, int multi,
                              double offX, double offY,
                              long long* readMsOut = nullptr,
                              bool livenessGate = false,
                              const SyncRecogParams* sync = nullptr,
                              bool forceSync = false) {
    const bool perf = getenv("GB_VISION_PERF") != nullptr;
    const long long _t3 = perf ? (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) : 0;

    cv::Mat crop;
    int cox = 0, coy = 0;
    // ★ 2026-12-10: To recognize a single frame of a picture, first perform a "long-term evidence" correction on the original picture (only overall translation, gate 15%).
    //   Mutable copies are required; connection stability (forceSync=false) is completely out of the question.
    std::vector<double> xs(xL), ys(yL);
    if (forceSync && !livenessGate)
        refineGridByEvidence(masked, spacing, (int)xs.size(), xs, ys, nullptr);
    cropBoard(masked, xs, ys, spacing, crop, cox, coy);

    GeoLike g;
    g.size = size;
    g.spacing = spacing;
    g.x_lines.resize(xs.size());
    for (size_t i = 0; i < xs.size(); ++i) g.x_lines[i] = xs[i] - cox;
    g.y_lines.resize(ys.size());
    for (size_t i = 0; i < ys.size(); ++i) g.y_lines[i] = ys[i] - coy;

    if (livenessGate) {
        Geometry chk;
        chk.x_lines = g.x_lines;
        chk.y_lines = g.y_lines;
        double live = gridLiveness(crop, chk);
        // ★★ 2026-10-13: 0.25 of the Gate Recovery Desktop Assistant (10-09) -- the optimization on 10-12 relaxed it to
        //   0.18, which is equivalent to allowing the cached geometry of "the geometry is not correct" to continue to produce the position coordinates (misplaced chess pieces will be missed/misread).
        //   0.25 is the old caliber: as long as the cache grid is not alive enough in the current frame, it will be false → upper full-screen relocation.
        if (live < 0.25) {
            ScanResult r = notFound(offX, offY, 0, "locked-grid-dead");
            r.diag.set("liveness", Json::makeNum(live));
            return r;
        }
    }

    if (const char* dp = getenv("GB_VISION_DUMP_CROP")) {
        cv::Mat bgr;
        cv::cvtColor(crop, bgr, cv::COLOR_RGB2BGR);
        cv::imwrite(dp, bgr);
        fprintf(stderr, "[dump] crop %dx%d ox=%d oy=%d spacing=%.3f x0=%.3f y0=%.3f\n",
                crop.cols, crop.rows, cox, coy, spacing,
                xs.front(), ys.front());
    }


    cv::Mat board, conf;
    Json diag;

    // ★ 2026-10-19: An additional measurement of "how is the grid doing" in a single frame of image recognition (whether the geometry is really on the line).
    //   For images that are rotated/perspective/occluded by the UI, the axis sampling will be significantly lower - this is "the geometry is correct but the lines are not."
    //   The only cheap signal that separates it from "the geometry is just not right".
    //   Note: The reading sub-function will **rebuild** the diag, so the value must be stored in the local variable first, and then written back to the diag.
    double liveForce = -1.0;
    if (forceSync && !livenessGate) {
        Geometry chk;
        chk.x_lines = g.x_lines;
        chk.y_lines = g.y_lines;
        liveForce = gridLiveness(crop, chk);
    }

    // ★★ 2026-10-18 Two-level fusion (user caliber: "Initially, use our code to locate the chessboard position, automatically select the chessboard, and identify the chessboard.
    //   After this is done, it will automatically switch to other people’s chess piece recognition layer”):
    //
    //   ① First level = **us**: new positioning (livenessGate=false, that is, this frame has just finished running findBoardRects +
    //      refineGrid), you still use the homemade readStonesAdaptive - the chessboard you get for the first time must be calibrated by yourself.
    //      Do not mix two sets of discriminators in the same frame.
    //   ② Second level = **Other's**: Geometry comes from host lock (last frame lock) or stab multiplexing (livenessGate=true) ⇒
    //      The chessboard has been positioned and stabilized by us, and it will automatically switch to readStonesSync (square-by-square determination + change recognition).
    //      The handover point is `stab.Adopt(...)` in scanSub: the frame in which the new positioning is successful is written to stab, and the next frame enters the multiplexing branch.
    //  ③ Cover-up: If the synchronization layer determines that the entire disk is of the same color (swamped, that is, suspect), it is considered untrustworthy - this frame returns to the self-made reader,
    //      Don't let one bad reading feed the whole plate to the engine.
    // ★ 2026-10-19: forceSync (single frame recognition) also uses sync - a single frame does not have "previous frame locked geometry" to wait, if not released
    //   Just always use self-made readers, and the five recognition thresholds are dead parameters for the recognition map.
    const bool useSync = (sync != nullptr) && (livenessGate || forceSync);
    // ★★ 2026-10-24 (User: "The adjustment of the connection identification parameters has failed"):
    //   In the reference implementation (lizzieyzy-next-readboard), the threshold is the **only criterion**, without any cover-up;
    //   We previously added "Loose threshold re-judgment/Return to self-made reading if judged to be of the same color/Return to self-made reading if the whole plate is empty/Partial comparison takeover"
    //   These changes will be **silently changed back** - the result of dragging the slider is exactly the same as the default value, which is equivalent to invalidating the parameter.
    //   Therefore: as long as one of the five thresholds is changed from the default value by the user, the **strict caliber** will be adopted (the judgment of sync is the final result);
    //   Only enable the backend chain when everything is kept as default (under the default value, these backends can still save the situation of "cannot read when changing the theme").
    auto recogIsDefault = [](const SyncRecogParams& p) {
        return p.grayOffset == 50 && p.blackOffset == 96 && p.whiteOffset == 96 &&
               p.blackPercent == 33 && p.whitePercent == 33;
    };
    const bool recogStrict = sync != nullptr && !recogIsDefault(*sync);
    if (useSync) {
        // ★ 2026-10-19: forceSync (single frame recognition) allows "full disk read → loose threshold re-judgment", see gbsync.cpp.
        //   Disabled when the user changes the threshold (otherwise the strict threshold reading will be automatically relaxed, and the parameter will appear to be invalid again).
        readStonesSync(crop, g, *sync, board, diag, /*allowRelax*/forceSync && !recogStrict);
        if (recogStrict) diag.set("recog_strict", Json::makeBool(true));
        bool swamped = (diag.find("suspect") && diag.find("suspect")->b);
        auto countStones = [](const cv::Mat& b) {
            int c = 0;
            for (int r = 0; r < b.rows; ++r)
                for (int k = 0; k < b.cols; ++k)
                    if (b.at<int8_t>(r, k) != (int8_t)EMPTY) ++c;
            return c;
        };
        const int cntSync = countStones(board);
        // ★★ 2026-10-19 (User: "Only the chessboard is recognized, and the chess pieces are often not automatically recognized"):
        //   When the picture recognition single frame reads "0 pieces", let the **self-made reader** read it again. Whoever reads out more words will use it.
        //   Loose threshold re-judgment (in gbsync) solves the problem of "the chess piece is smaller than the grid"; the self-made reader solves the problem of "how to adjust the threshold"
        //   Another category that can’t be read. Both are only triggered in forceSync (image recognition single frame), and the connection stability is not affected.
        const bool emptyFrame = (cntSync == 0);
        if (!recogStrict && (swamped || (emptyFrame && forceSync))) {
            cv::Mat boardA, confA;
            Json diagA;
            readStonesAdaptive(crop, g, boardA, confA, diagA);
            const int cntA = countStones(boardA);
            if (swamped || cntA > cntSync) {
                board = boardA;
                diag = diagA;
                diag.set("sync_fallback", Json::makeStr(swamped ? "swamped" : "empty"));
                if (cntA > cntSync) diag.set("reader", Json::makeStr("self"));
            } else {
                diag.set("sync_fallback_tried", Json::makeBool(true));
                diag.set("reader", Json::makeStr("sync"));
            }
        } else {
            diag.set("reader", Json::makeStr("sync"));
        }
    } else {
    readStonesAdaptive(crop, g, board, conf, diag);
    if (sync) diag.set("reader", Json::makeStr("self"));   // The first level: own positioning + reading

    {
        bool sus0 = (diag.find("suspect") && diag.find("suspect")->b);
        if (sus0) {
            cv::Mat crop2;
            int cx2 = 0, cy2 = 0;
            cropBoard(masked, xL, yL, spacing, crop2, cx2, cy2, 2.0);
            if (crop2.cols > crop.cols || crop2.rows > crop.rows) {
                GeoLike g2;
                g2.size = size;
                g2.spacing = spacing;
                g2.x_lines.resize(xs.size());
                for (size_t i = 0; i < xs.size(); ++i) g2.x_lines[i] = xs[i] - cx2;
                g2.y_lines.resize(ys.size());
                for (size_t i = 0; i < ys.size(); ++i) g2.y_lines[i] = ys[i] - cy2;
                cv::Mat board2, conf2;
                Json diag2;
                readStonesAdaptive(crop2, g2, board2, conf2, diag2);
                bool sus2 = (diag2.find("suspect") && diag2.find("suspect")->b);
                if (!sus2) {
                    crop = crop2; cox = cx2; coy = cy2;
                    g = g2; board = board2; conf = conf2; diag = diag2;
                    diag.set("wide_crop_retry", Json::makeBool(true));
                }
            }
        }
    }
    }

    // ★★ 2026-10-19 (User: "I'm not very smart at recognizing pictures. I can clearly recognize them but not recognize them. Optimize the adaptability of pictures"):
    //   The third layer is the bottom line - **Local comparison reading** (readStonesLocal).
    //   If the result of reaching this point is "obviously not like a game of chess" (all empty / only one color / the number of pieces exceeds 60% / the difference between black and white > 6 /
    //   suspect), let the partial comparison read it again; only take over if it reads decently.
    //   Typical rescue scenarios:
    //     · Dark theme board: The black stones are only slightly darker than the background color, and the absolute threshold (≤96) cannot determine it. ⇒ Only white stones remain in the whole board;
    //     · Light-colored wooden disk: The background color of the space itself is ≥159, and the white stone determines that the **empty disk** will be read as a full disk of white (W=200+);
    //     · Screenshot scaling/coordinate margins result in a low proportion of black and white subtitles.
    //   It is only enabled in a single frame of image recognition (forceSync), and the connection stability is not affected (it is not cost-effective to run one more sample per frame).
    //   ★ 2026-10-24: Disabled when the user changes the threshold (same as recogStrict, the parameter is the conclusion).
    if (forceSync && !recogStrict) {
        int b0 = 0, w0 = 0;
        countBoard(board, b0, w0);
        const bool sus0b = (diag.find("suspect") && diag.find("suspect")->b);
        if (boardLooksBroken(b0, w0, size, sus0b)) {
            cv::Mat boardL;
            Json diagL;
            readStonesLocal(crop, g, boardL, diagL);
            int b1 = 0, w1 = 0;
            countBoard(boardL, b1, w1);
            const bool sus1 = (diagL.find("suspect") && diagL.find("suspect")->b);
            if (boardLooksSane(b1, w1, size, sus1) &&
                boardLooksBroken(b0, w0, size, sus0b)) {
                board = boardL;
                diag = diagL;
                diag.set("local_takeover", Json::makeBool(true));
                diag.set("prev_black", Json::makeInt(b0));
                diag.set("prev_white", Json::makeInt(w0));
            } else {
                diag.set("local_checked", Json::makeBool(true));
                diag.set("local_b", Json::makeInt(b1));
                diag.set("local_w", Json::makeInt(w1));
            }
        }
        // Still broken after both pixel readers: let the patch CNN arbitrate.
        {
            countBoard(board, b0, w0);
            const bool susNow = (diag.find("suspect") && diag.find("suspect")->b);
            // Parity is the cheapest global invariant in gomoku: black moves on odd
            // numbers, white on even, so |black - white| can never exceed 1. A board
            // that violates it cannot be numbered 1..N no matter how well the digits
            // were read - that was 23 of the 25 remaining failures.
            const bool parityBad = std::abs(b0 - w0) > 1;
            if (boardLooksBroken(b0, w0, size, susNow) || parityBad) {
                // ★ 2026-12-09: CNN arbitration only allows **improved** parity invariants.
                //   It was actually measured that a question with white stones on a white background (originally only 2 stones different from black and white) was changed by arbitration by 45 squares.
                //   The whole board became 43 black and 0 white - the more it was repaired, the worse it got. Save a copy here first, and then change it if
                //   |Black-White| If it does not become smaller, it will roll back as a whole.
                const cv::Mat before = board.clone();
                const int parity0 = std::abs(b0 - w0);
                const int flips = refineStonesWithCnn(crop, g, board,
                                                     parityBad ? 0.80f : 0.93f);
                if (flips > 0) {
                    int b2 = 0, w2 = 0;
                    countBoard(board, b2, w2);
                    // ★ 2026-12-09: The odd-even becomes better but the chess pieces disappear in a large area, and the reading is also bad (actual measurement: 42 pieces →
                    //   8 pieces, |B-W| dropped from 18 to 6 is considered an "improvement"). If the number collapses more than half, it will be rolled back directly.
                    const bool collapsed = (b0 + w0) > 8 && (b2 + w2) < (b0 + w0) * 6 / 10;
                    if (std::abs(b2 - w2) >= parity0 || collapsed) {
                        before.copyTo(board);
                        diag.set("cnn_reject", Json::makeInt(flips));
                        diag.set("cnn_reject_parity", Json::makeInt(std::abs(b2 - w2)));
                        if (collapsed) diag.set("cnn_reject_collapse", Json::makeInt(b2 + w2));
                    } else {
                        diag.set("cnn_refined", Json::makeInt(flips));
                        diag.set("cnn_black", Json::makeInt(b2));
                        diag.set("cnn_white", Json::makeInt(w2));
                    }
                } else {
                    diag.set("cnn_refine", Json::makeStr("no-change"));
                }
            }
        }
        if (liveForce >= 0.0 && diag.type == Json::OBJ)
            diag.set("liveness", Json::makeNum(liveForce));

        // ★★ 2026-10-19: Self-healing of one grid misalignment (see uniformEdgeShift comment).
        //   When there is white space/UI outside the chessboard in the screenshot, the 15th line is often positioned outside the chessboard - appearing as the outermost row/column.
        //   A whole row of the same color (actual measurement: a whole row of 15 white pieces on a 900px screenshot = the background color of the page is used as chess pieces).
        //   Move the entire grid one space and reread it. As long as there is no longer "the same color in the entire row" after the shift, use it.
        if (sync) {
            int sdx = 0, sdy = 0;
            if (uniformEdgeShift(board, sdx, sdy)) {
                GeoLike g2 = g;
                for (size_t t = 0; t < g2.x_lines.size(); ++t) g2.x_lines[t] += sdx * g.spacing;
                for (size_t t = 0; t < g2.y_lines.size(); ++t) g2.y_lines[t] += sdy * g.spacing;
                cv::Mat b2; Json d2;
                readStonesSync(crop, g2, *sync, b2, d2, /*allowRelax*/false);
                int ux = 0, uy = 0;
                if (!uniformEdgeShift(b2, ux, uy)) {
                    int nb2 = 0, nw2 = 0;
                    countBoard(b2, nb2, nw2);
                    if (nb2 + nw2 > 0) {
                        board = b2;
                        diag = d2;
                        diag.set("grid_shift", Json::makeStr(std::to_string(sdx) + "," + std::to_string(sdy)));
                    }
                }
            }
        }
    }
    if (perf && readMsOut)
        *readMsOut = (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) - _t3;

    ScanResult res;
    res.ok = true;
    res.found = true;
    res.ox = offX;
    res.oy = offY;
    res.suspect = diag.find("suspect") && diag.find("suspect")->b;
    res.multiBoard = multi;
    res.diag = diag;

    // The number of chess pieces: The grayscale numbers in the center are given priority; incomplete readings are arranged from the center outwards (recognition order required by the user).
    // Calculate the serial number first: the high-confidence number will correct the misread color of the chess piece, and then use the board to generate a black and white list.
    // Make sure the moves are of the same color caliber as black/white.
    // ★ 2026-12-09 Debugging: GB_VISION_DUMP_OVERLAY=<png> Output the "grid + judgment result" overlay diagram,
    //   Use it to visually confirm the panel positioning and frame-by-frame color when reading images and adjusting parameters.
    if (const char* ovp = getenv("GB_VISION_DUMP_OVERLAY")) {
        cv::Mat vis = crop.clone();
        if (vis.type() == CV_8UC3) {
            for (double x : g.x_lines)
                cv::line(vis, cv::Point((int)std::lround(x), 0),
                         cv::Point((int)std::lround(x), vis.rows - 1), cv::Scalar(255, 200, 0), 1);
            for (double y : g.y_lines)
                cv::line(vis, cv::Point(0, (int)std::lround(y)),
                         cv::Point(vis.cols - 1, (int)std::lround(y)), cv::Scalar(255, 200, 0), 1);
            for (int j = 0; j < board.rows; ++j) {
                for (int i = 0; i < board.cols; ++i) {
                    const int8_t v = board.at<int8_t>(j, i);
                    if (!v) continue;
                    const cv::Point p((int)std::lround(g.x_lines[i]), (int)std::lround(g.y_lines[j]));
                    const int rr = std::max(3, (int)std::lround(g.spacing * 0.16));
                    cv::circle(vis, p, rr, (v == BLACK) ? cv::Scalar(0, 0, 0) : cv::Scalar(255, 255, 255), -1);
                    cv::circle(vis, p, rr + 1, (v == BLACK) ? cv::Scalar(0, 255, 0) : cv::Scalar(255, 0, 0), 1);
                }
            }
            cv::cvtColor(vis, vis, cv::COLOR_RGB2BGR);
            cv::imwrite(ovp, vis);
        }
    }
    // ★★ 2026-12-09: The quality of a single frame of image recognition is guaranteed - dynamically search candidate readings when black and white do not alternate (see rescueReadBoard).
    //   It does not depend on whether the caller has passed the sync threshold: if it is not passed, use the default 5 items and try anyway (the quality of image recognition requires quality).
    if (forceSync && !recogStrict) {
        static const SyncRecogParams kDefaultParams;
        rescueReadBoard(crop, g, sync ? *sync : kDefaultParams, board, diag);
    }
    if (!recogStrict) repairParity(board, crop, g, diag);
    // ★ 2026-12-09 Debugging: GB_VISION_DUMP_CNN=<csv> Outputs the classification and confidence of CNN of chess pieces one by one,
    //   It is used to determine whether the "color misreading" is a pixel threshold problem or whether the CNN cannot tell.
    if (const char* cnnDump = getenv("GB_VISION_DUMP_CNN")) {
        if (gb::cnn::ready() && crop.type() == CV_8UC3) {
            FILE* fp = fopen(cnnDump, "w");
            if (fp) {
                fprintf(fp, "i,j,cls,conf,pEmpty,cur\n");
                for (int j = 0; j < board.rows; ++j) {
                    for (int i = 0; i < board.cols; ++i) {
                        const cv::Mat patch = stonePatchBgr(crop, g.x_lines[i], g.y_lines[j], g.spacing);
                        if (patch.empty()) continue;
                        float conf = 0.f, pEmpty = 0.f;
                        const int cls = gb::cnn::stoneClassify(patch, &conf, &pEmpty);
                        fprintf(fp, "%d,%d,%d,%.3f,%.3f,%d\n", i, j, cls, conf, pEmpty,
                                (int)board.at<int8_t>(j, i));
                    }
                }
                fclose(fp);
            }
        }
    }
    res.diag = diag;                     // The parity patching is written into diag, please patch it here.
    res.moveOrder = readStoneMoveNumbers(crop, g, board, /*strict=*/forceSync);

    int n = board.rows;
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c) {
            int8_t v = board.at<int8_t>(r, c);
            if (v == BLACK) res.black.emplace_back(c, r);
            else if (v == WHITE) res.white.emplace_back(c, r);
        }

    Json br = Json::makeObj();
    br.set("x", Json::makeNum(xs.front()));
    br.set("y", Json::makeNum(ys.front()));
    br.set("w", Json::makeNum(xs.back() - xs.front()));
    br.set("h", Json::makeNum(ys.back() - ys.front()));
    res.boardRect = br;

    Json gj = Json::makeObj();
    Json xa = Json::makeArr(), ya = Json::makeArr();
    for (double v : xL) xa.push(numD(v));
    for (double v : yL) ya.push(numD(v));
    gj.set("x_lines", xa);
    gj.set("y_lines", ya);
    gj.set("spacing", Json::makeNum(spacing));
    gj.set("size", Json::makeInt(size));
    res.geometry = gj;
    res.crop = crop;
    return res;
}

ScanResult scanSub(const cv::Mat& rgbIn, int size, const ScanHint& hint,
                   const std::vector<ExcludeRect>& exclude, bool probe,
                   double offX, double offY, const LockedGeo* locked,
                   const SyncRecogParams* sync, bool forceSync) {
    
    const bool perf = getenv("GB_VISION_PERF") != nullptr;
    long long tPrepMs = 0, tFindMs = 0, tRefineMs = 0, tReadMs = 0;
  const long long _t0 = perf ? (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) : 0;
  // Grid phase correction: measured on 148 samples, it is net negative (it will push the originally aligned grid to a bias, lose white pieces, and lose hands).
  // So it is closed by default and only opened with GB_VISION_PHASE_ON=1 during troubleshooting.
  g_gbPhaseFix = forceSync && getenv("GB_VISION_PHASE_ON") != nullptr;

  
  cv::Mat masked = rgbIn.clone();
  maskExcluded(masked, exclude, (int)offX, (int)offY);

  // ★ 2026-10-14 (User: "Recognizing chess pieces is very fast in the early stage, but becomes slower as the game time becomes longer. Is it because of pipeline accumulation?")
  //   Actual positioning (real running log %TEMP%\GomokuTrainer.log + pipeline benchmark tools/_bench_pipe.cpp):
  //   Not pipe stacking - pipes/shm/outbox are all bounded and smooth (median 30~54ms for 300 bursts with no growth).
  //   The real culprit is **suspect frame duplicate full search**: reading subscripts only takes ~50-150ms when geometry lock/cache hit, but reading
  //   suspect (the more chess pieces, the easier it is: welting/occlusion/low confidence) will ①2x clipping and rereading ②stab cache rereading
  //   ③Fall again to findBoardRects+refineGrid+read for the third time - search the same pixels over and over again, single tick from
  //   ~0.3s increased to 0.5-1s (p90 4.7s, superimposed auto full-screen research window up to 10.7s), which is exactly
  //   "The further back you go, the slower it gets." Correction: When the geometry is still alive, the entire area of ​​the suspect frame is re-searched and limited to 1.2 seconds once**.
  //   The suspect result is directly returned to the host in the window (the page itself has suspectTip processing, the behavior remains unchanged, only the
  //   Needless repeated searches); liveness (geometric failure) is not restricted and can be relocated as usual.
  //   (2026-10-14 11:19 I once tried "Locked suspects will all leave early and not automatically search all" according to the user plan.
  //    Real machine feedback is slower - once the locked geometry is distorted, it is suspected that the page/engine will be refreshed every frame
  //    Repeated recalculation; the entire project has been rolled back to this limited version. Please see the git-less project log for rollback. )
  ScanResult suspectHold;
  bool haveSuspectHold = false;

  if (locked && locked->has && !probe &&
      (int)locked->xLines.size() == size && (int)locked->yLines.size() == size &&
      locked->spacing > 0) {
      long long readMs = 0;
      ScanResult r = finishWithGeometry(masked, size, locked->xLines, locked->yLines,
                                        locked->spacing, 0, offX, offY, &readMs,
                                        true, sync, forceSync);
      if (perf)
          fprintf(stderr, "[perf] locked scan size=%d read=%lldms suspect=%d\n",
                  size, readMs, (int)r.suspect);
      if (r.found && !r.suspect) return r;
      if (r.found) { suspectHold = r; haveSuspectHold = true; }
  }

  static StabGeo stab;
  // ★★ 2026-10-13 (User: "The accuracy of current chessboard recognition is low" + "The logic of automatic frame selection of chessboards, learn the desktop version
  //   Assistant parameters and algorithms"):
  //   10-12 21:10 The "frame difference multiplexing" performance optimization (280ms → 118ms) completely determines whether the chessboard has moved.
  //   Deleted ** - only `stab.sp > 0` is left, just use the geometry of the previous frame to read the subscript, and set the liveness gate
  //   Relaxed from 0.25 to 0.18. Consequences: When the chessboard is dragged/the window is scaled/the page is scrolled/the border is changed when the platform is changed,
  //   Still use the **expired line position** to read the sub ⇒ The whole market is misaligned, which is "low accuracy".
  //   The desktop version assistant (Desktop version/, the 10-09 version) uses the one with boardWindowChanged judgment**
  //   The old parameters are restored here according to their caliber: the geometric fingerprint has changed (average grayscale difference > 2.2) ⇒ full-screen relocation.
  //   (A chess piece only occupies ~0.2% of the window area, and the fingerprint difference is about 0.3 ≪ 2.2, so a normal move will not trigger a rescan.
  //    The speedup of reuse is still retained; only the board is actually moved before rescanning. )
  // ★ 2026-10-18 Revision: Geometry reuse is no longer closed for sync - sync now only replaces "piece determination",
  //   The chessboard positioning still uses self-made logic, so this cache geometry reuse is also safe and necessary for sync (otherwise it will be required every frame
  //   Re-finding the board is the source of "the calculation is fast but inaccurate/the board is not square").
  if (!probe && stab.has && (int)stab.xl.size() == size && (int)stab.yl.size() == size &&
      stab.sp > 0 && !boardWindowChanged(masked, stab.xl, stab.yl, stab.sp)) {
      long long readMs = 0;
      ScanResult r = finishWithGeometry(masked, size, stab.xl, stab.yl, stab.sp,
                                        0, offX, offY, &readMs, true, sync, forceSync);
      if (perf)
          fprintf(stderr, "[perf] scan reuse cached geo read=%lldms suspect=%d (no find/refine)\n",
                  readMs, (int)r.suspect);
      if (r.found && !r.suspect) return r;
      if (r.found) { suspectHold = r; haveSuspectHold = true; }
      if (perf) fprintf(stderr, "[perf] scan reuse fell back (found=%d suspect=%d)\n",
                        (int)r.found, (int)r.suspect);
  }

  if (haveSuspectHold) {
      // ★ The window is 2500ms - it must be greater than the 2s steady-state period of the host scan cycle (watch event triggers +
      //   2000ms, otherwise the full search will be re-released every tick under the steady-state suspect storm, and the current limit will be in vain.
      //   Cost: True mesh drift recovery is delayed by at most one window (complete geometry failure is still covered by the liveness gate,
      //   Not subject to this current limit, full screen relocation immediately).
      static DWORD s_lastGeoFullRetry = 0;
      DWORD nowMs = GetTickCount();
      bool geoAlive = (locked && locked->has && (int)locked->xLines.size() == size &&
                       (int)locked->yLines.size() == size && locked->spacing > 0) ||
                      (stab.has && (int)stab.xl.size() == size && stab.sp > 0);
      if (geoAlive && nowMs - s_lastGeoFullRetry < 2500)
          return suspectHold;            // ★ Within the current limiting window: report suspect directly without re-searching the entire area.
      s_lastGeoFullRetry = nowMs;        // Outside the window: Allow a full search and refresh the clock
  }

  // ★★ 2026-10-18 Revision (User: "Only self-made positioning, disable sync's Hough disk search"):
  //   The connection recognition maintains a mixed caliber - the chessboard positioning always uses the self-made findBoardRects + refineGrid (square, stable border),
  //   Only the "black and white determination of chess pieces" uses syncCellInfo of the synchronization algorithm. sync tool's locateBoardSync (HoughLinesP
  //   Independently find gapV/gapH) **No longer access the connection identification path**: It will change the square grid to a non-square and let you find the disk
  //   Running Hough one more time is the reason why "the board is not square and the recognition is slow". The function body is retained (not wired) for easy rollback.
  cv::Mat gray;
    cv::cvtColor(masked, gray, cv::COLOR_RGB2GRAY);
    if (perf) {
        tPrepMs = (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) - _t0;
    }

    bool haveCand = false;
    BoardCand cand;
    int multi = 0;
    if (probe) {
        
        std::vector<BoardCand> tops = findBoardRects(gray, size, 8, 6);
        if (!tops.empty()) {
            cand = tops[0];
            haveCand = true;
            multi = countDistinctBoards(tops);
        }
    }
    const long long _t1 = perf ? (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) : 0;
    // ★★ 2026-10-19 (User: "I'm not very smart at recognizing pictures. I can clearly recognize them but not recognize them. Optimize the adaptability of pictures"):
    //   The search/finalization process is upgraded from "only try the first candidate" to **ladder retry**:
    //     Lane 1: original image grayscale, topn=4, refine one by one (in the past, only the first candidate was refined, and if it was wrong for a whole frame, it would be discarded)
    //     Lane 2: 3×3 Gaussian (suppresses JPEG blocking/camera noise)
    //     Lane 3: CLAHE equalization (uneven lighting/low contrast)
    //     Lane 4: 1.5× zoom (thin lines and checkerboard are small in the entire image)
    //   Only go down if the front lane fails - the normal map will still take the original time.
    bool haveGeo = false;
    RefineResult geo;
    int lane = 0;
    auto attempt = [&](const cv::Mat& gimg, const cv::Mat& rgbimg, double sc,
                       int minLines, int topn) -> bool {
        std::vector<BoardCand> cs = findBoardRects(gimg, size, minLines, topn);
        for (size_t k = 0; k < cs.size(); ++k) {
            RefineResult r = refineGrid(rgbimg, cs[k], size);
            if (!r.ok) continue;
            cand = cs[k];
            if (sc != 1.0) {
                for (size_t t = 0; t < r.xLines.size(); ++t) r.xLines[t] /= sc;
                for (size_t t = 0; t < r.yLines.size(); ++t) r.yLines[t] /= sc;
                r.spacing /= sc;
                cand.x0 /= sc; cand.x1 /= sc; cand.y0 /= sc; cand.y1 /= sc; cand.step /= sc;
            }
            geo = r;
            haveGeo = true;
            return true;
        }
        return false;
    };

    if (haveCand) {                                   // probe: Candidates already exist
        geo = refineGrid(masked, cand, size);
        haveGeo = geo.ok;
        lane = 1;
    } else if (hint.has && searchNear(gray, hint, size, cand)) {
        geo = refineGrid(masked, cand, size);
        haveGeo = geo.ok;
        lane = 1;
    }
    if (!haveGeo) {
        const int topn = forceSync ? 4 : 1;
        if (attempt(gray, masked, 1.0, 8, topn)) {
            lane = 1;
        } else if (forceSync) {
            // The following three items are only for single frame recognition: When the connection is stable and there is no chessboard (not in the game/the window is blocked), it will run every shot.
            // Four sets of preprocessing will directly fill up the 2s scan cycle, which is not worth the gain.
            cv::Mat gb, rgbB;
            cv::GaussianBlur(gray, gb, cv::Size(3, 3), 0);
            cv::cvtColor(gb, rgbB, cv::COLOR_GRAY2RGB);
            if (attempt(gb, rgbB, 1.0, 8, topn)) {
                lane = 2;
            } else {
                cv::Mat eq, rgbE;
                cv::Ptr<cv::CLAHE> clahe = cv::createCLAHE(3.0, cv::Size(8, 8));
                clahe->apply(gray, eq);
                cv::cvtColor(eq, rgbE, cv::COLOR_GRAY2RGB);
                if (attempt(eq, rgbE, 1.0, 7, topn)) {
                    lane = 3;
                } else {
                    cv::Mat big, gbig;
                    cv::resize(masked, big, cv::Size(), 1.5, 1.5, cv::INTER_CUBIC);
                    cv::cvtColor(big, gbig, cv::COLOR_RGB2GRAY);
                    if (attempt(gbig, big, 1.5, 8, topn)) lane = 4;
                }
            }
        }
    }
    // Lane 5 (only for picture recognition): First frame the chessboard area according to edge density, and then find the board in the area - special treatment
    // "The analysis panel/text table hangs on the right side of the chessboard" and the grid lines are widened to a screenshot of the entire picture.
    if (!haveGeo && forceSync) {
        int bx0 = 0, by0 = 0, bx1 = gray.cols, by1 = gray.rows;
        if (denseBoardRegion(gray, bx0, by0, bx1, by1)) {
            const cv::Rect rr(bx0, by0, bx1 - bx0, by1 - by0);
            cv::Mat cg = gray(rr), crgb = masked(rr);
            if (attempt(cg, crgb, 1.0, 8, 4)) {
                for (double& v : geo.xLines) v += bx0;
                for (double& v : geo.yLines) v += by0;
                cand.x0 += bx0; cand.x1 += bx0;
                cand.y0 += by0; cand.y1 += by0;
                for (double& v : cand.vx) v += bx0;
                for (double& v : cand.hy) v += by0;
                lane = 5;
                if (getenv("GB_VISION_TRACE"))
                    fprintf(stderr, "[trace] lane5 dense region (%d,%d)-(%d,%d)\n", bx0, by0, bx1, by1);
            }
        }
    }
    if (perf) {
        tFindMs = (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) - _t1;
    }
    if (!haveGeo) {
        if (perf) fprintf(stderr, "[perf] scan size=%d found=0 prep=%lldms find=%lldms\n",
                          size, (long long)tPrepMs, (long long)tFindMs);
        return notFound(offX, offY, 0, "no-board");
    }

    const long long _t2 = perf ? (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) : 0;
    if (perf) {
        tRefineMs = (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) - _t2;
    }
    if (geo.ok) {
        
        double spTmp = geo.spacing != 0 ? geo.spacing : cand.step;
        if (stab.Adopt(geo.xLines, geo.yLines, spTmp)) {
            geo.spacing = spTmp;
            if (perf) fprintf(stderr, "[perf] scan stab=adopted-prev(noise jitter suppressed)\n");
        } else {
            geo.spacing = spTmp;
            if (perf) fprintf(stderr, "[perf] scan stab=adopted-new(board moved or first)\n");
        }
        // ★ Two-level fusion handover: This frame is the chessboard we have positioned ourselves, and we immediately sow the window fingerprint into it.
        //   The stab multiplexing branch of the next frame can be directly hit. ⇒ Automatically switch to the synchronization read from the second frame.
        boardFpStore(masked, geo.xLines, geo.yLines, spTmp);
    }
    double spacing = geo.spacing != 0 ? geo.spacing : cand.step;
    
    // ★ 2026-10-18 Revision: Orthogonal geometry produced by self-made positioning (findBoardRects + refineGrid) →
    //   The reader is replaced with syncCellInfo of the interactive algorithm (when sync is not empty).
    ScanResult res = finishWithGeometry(masked, size, geo.xLines, geo.yLines,
                                        spacing, multi, offX, offY, &tReadMs, false, sync, forceSync);
    if (lane > 1 && res.diag.type == Json::OBJ) res.diag.set("lane", Json::makeInt(lane));
    if (perf) {
        fprintf(stderr, "[perf] scan size=%d found=%d prep=%lldms find=%lldms refine=%lldms read=%lldms total=%lldms\n",
                size, 1, (long long)tPrepMs, (long long)tFindMs, (long long)tRefineMs,
                (long long)tReadMs,
                (long long)(cv::getTickCount() * 1000 / cv::getTickFrequency()) - _t0);
    }
    return res;
}

}  

ScanResult scanOnce(const cv::Mat* rgbIn, int size, const ScanHint& hint,
                    const std::vector<ExcludeRect>& exclude, bool probe,
                    const std::vector<int>* region, const LockedGeo* locked,
                    const SyncRecogParams* sync, bool forceSync) {
    cv::Mat owned;
    const cv::Mat* rgb = rgbIn;
    double offX = 0, offY = 0;
    bool directRegion = false;     // ★ The image itself is the region (capture the entire screen and then crop it)
    if (!rgb) {
        int ox = 0, oy = 0;
        CapSelect();
        // ★ 2026-10-18: The connection is stable and only the "framed area" can be read for each shot. Just press region to grab it directly.
        //   There is no need to capture the entire screen and then crop it (see the captureScreenRect comment for details). Automatically revert to the full screen when crossing the boundary/failure.
        if (region && region->size() >= 4 && g_capMode == CapMode::GDI) {
            directRegion = captureScreenRect(
                owned, ox, oy,
                iRound((double)(*region)[0]), iRound((double)(*region)[1]),
                iRound((double)(*region)[2]), iRound((double)(*region)[3]));
        }
        if (!directRegion && !captureScreen(owned, ox, oy)) {
            ScanResult r;
            r.ok = false;
            r.diag = Json::makeObj();
            r.diag.set("reason", Json::makeStr("capture-failed"));
            return r;
        }
        rgb = &owned;
        offX = ox;
        offY = oy;
    } else {
        offX = screenOx;
        offY = screenOy;
    }

    if (region && region->size() >= 4) {
        int oxI = iRound(offX), oyI = iRound(offY);
        int rx0 = iRound((double)(*region)[0]), ry0 = iRound((double)(*region)[1]);
        int rw0 = iRound((double)(*region)[2]), rh0 = iRound((double)(*region)[3]);
        // directRegion: The image body is this area, and the offset of the area within the image is always 0; otherwise, it is cropped according to the offset within the entire screen image.
        int rx = directRegion ? 0 : rx0 - oxI, ry = directRegion ? 0 : ry0 - oyI;
        int h = rgb->rows, w = rgb->cols;
        rx = std::max(0, std::min(rx, w - 1));
        ry = std::max(0, std::min(ry, h - 1));
        int rw = std::max(1, std::min(rw0, w - rx));
        int rh = std::max(1, std::min(rh0, h - ry));
        // Absolute coordinates of the origin of the subgraph (bx, by): used to convert the locked/geometry of absolute coordinates into local coordinates of the subgraph,
        // And translate the result from local coordinates back to absolute coordinates.
        int bx = directRegion ? rx0 : rx, by = directRegion ? ry0 : ry;

        cv::Mat sub = directRegion ? owned : (*rgb)(cv::Rect(rx, ry, rw, rh)).clone();
        if (!exclude.empty()) {
            
            maskExcluded(sub, exclude, rx0, ry0);
        }
        
        LockedGeo lg;
        const LockedGeo* useLocked = nullptr;
        if (locked && locked->has && (int)locked->xLines.size() == size &&
            (int)locked->yLines.size() == size && locked->spacing > 0) {
            lg.has = true;
            lg.spacing = locked->spacing;
            lg.xLines.resize(locked->xLines.size());
            for (size_t i = 0; i < locked->xLines.size(); ++i) lg.xLines[i] = locked->xLines[i] - bx;
            lg.yLines.resize(locked->yLines.size());
            for (size_t i = 0; i < locked->yLines.size(); ++i) lg.yLines[i] = locked->yLines[i] - by;
            useLocked = &lg;
        }
        ScanResult res = scanSub(sub, size, ScanHint{}, {}, probe, 0, 0, useLocked, sync, forceSync);
        if (res.found) {
            shiftJsonNum(res.boardRect, "x", bx);
            shiftJsonNum(res.boardRect, "y", by);
            shiftJsonArr(res.geometry, "x_lines", bx);
            shiftJsonArr(res.geometry, "y_lines", by);
            res.ox = offX + rx;      // When directRegion, offX=rx0, rx=0 → still the absolute coordinates of the upper left corner of the region
            res.oy = offY + ry;
        }
        return res;
    }
    return scanSub(*rgb, size, hint, exclude, probe, offX, offY, locked, sync, forceSync);
}

std::vector<BoardRectCand> snapBoardRects(const cv::Mat& gray, int lineCount, int topn) {
    std::vector<BoardRectCand> out;
    for (const BoardCand& c : findBoardRects(gray, lineCount, 8, topn)) {
        BoardRectCand r;
        r.x0 = c.x0; r.y0 = c.y0; r.x1 = c.x1; r.y1 = c.y1;
        r.step = c.step; r.score = c.score;
        out.push_back(r);
    }
    return out;
}

}  
