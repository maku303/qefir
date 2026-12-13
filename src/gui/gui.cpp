#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "gui.h"
#include "fft.h"
#include "queue.h"
#include "audioIO.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

extern std::atomic<bool> audioRunning;
extern std::atomic<bool> g_record;   // AudioIO tees output blocks to AudioCapture while set

namespace {

constexpr size_t FFT_SIZES[] = {512, 1024, 2048, 4096, 8192, 16384};
const char* FFT_SIZE_LABELS[] = {"512", "1024", "2048", "4096", "8192", "16384"};
constexpr size_t HOP_SIZES[] = {64, 128, 256, 512, 1024};
const char* HOP_LABELS[] = {"64", "128", "256", "512", "1024"};
constexpr float AVG_TIMES[] = {0.0f, 0.1f, 0.3f, 1.0f, 3.0f};
const char* AVG_LABELS[] = {"Off", "100 ms", "300 ms", "1 s", "3 s"};
const char* CHANNEL_LABELS[] = {"Ch 1", "Ch 2", "Ch 3", "Ch 4"};
const char* COLOURMAP_LABELS[] = {"Inferno", "Viridis", "Grayscale"};

const ImU32 CHANNEL_COLOURS[] = {
    IM_COL32(80, 220, 140, 255), IM_COL32(90, 170, 255, 255),
    IM_COL32(255, 180, 60, 255), IM_COL32(230, 100, 200, 255)};
const ImU32 COL_BG          = IM_COL32(18, 18, 22, 255);
const ImU32 COL_GRID        = IM_COL32(52, 52, 60, 255);
const ImU32 COL_GRID_MAJOR  = IM_COL32(85, 85, 96, 255);
const ImU32 COL_GRID_IMAGE  = IM_COL32(255, 255, 255, 45);
const ImU32 COL_TEXT        = IM_COL32(190, 190, 200, 255);
const ImU32 COL_FRAME       = IM_COL32(130, 130, 140, 255);
const ImU32 COL_CLIP        = IM_COL32(230, 60, 60, 200);
const ImU32 COL_CURSOR      = IM_COL32(255, 255, 255, 110);
const ImU32 COL_PEAK        = IM_COL32(255, 210, 80, 200);
const ImU32 COL_TRIGGER     = IM_COL32(255, 140, 40, 150);

constexpr float LOG_F_MIN = 20.0f;

// ---------------------------------------------------------------- colour maps
// Polynomial fits of matplotlib's inferno / viridis.
const float INFERNO[7][3] = {
    {0.0002189403691192265f, 0.001651004631001012f, -0.01948089843709184f},
    {0.1065134194856116f, 0.5639564367884091f, 3.932712388889277f},
    {11.60249308247187f, -3.972853965665698f, -15.9423941062914f},
    {-41.70399613139459f, 17.43639888205313f, 44.35414519872813f},
    {77.162935699427f, -33.40235894210092f, -81.80730925738993f},
    {-71.31942824499214f, 32.62606426397723f, 73.20951985803202f},
    {25.13112622477341f, -12.24266895238567f, -23.07032500287172f}};
const float VIRIDIS[7][3] = {
    {0.2777273272234177f, 0.005407344544966578f, 0.3340998053353061f},
    {0.1050930431085774f, 1.404613529898575f, 1.384590162594685f},
    {-0.3308618287255563f, 0.214847559468213f, 0.09509516302823659f},
    {-4.634230498983486f, -5.799100973351585f, -19.33244095627987f},
    {6.228269936347081f, 14.17993336680509f, 56.69055260068105f},
    {4.776384997670288f, -13.74514537774601f, -65.35303263337234f},
    {-5.435455855934631f, 4.645852612178535f, 26.3124352495832f}};

using ColourLut = std::array<ImU32, 256>;

ImU32 polyColour(const float c[7][3], float t)
{
    float rgb[3];
    for (int k = 0; k < 3; ++k)
    {
        float v = c[6][k];
        for (int i = 5; i >= 0; --i)
            v = v * t + c[i][k];
        rgb[k] = std::clamp(v, 0.0f, 1.0f);
    }
    return IM_COL32(int(rgb[0] * 255.0f + 0.5f), int(rgb[1] * 255.0f + 0.5f), int(rgb[2] * 255.0f + 0.5f), 255);
}

const std::array<ColourLut, 3>& colourLuts()
{
    static const std::array<ColourLut, 3> luts = [] {
        std::array<ColourLut, 3> l{};
        for (int i = 0; i < 256; ++i)
        {
            const float t = i / 255.0f;
            l[0][i] = polyColour(INFERNO, t);
            l[1][i] = polyColour(VIRIDIS, t);
            l[2][i] = IM_COL32(i, i, i, 255);
        }
        return l;
    }();
    return luts;
}

inline ImU32 dbToColour(const ColourLut& lut, float db, float dbMin, float dbMax)
{
    const float t = (db - dbMin) / (dbMax - dbMin);
    return lut[std::clamp(int(t * 255.0f + 0.5f), 0, 255)];
}

// ---------------------------------------------------------------- axes / helpers
struct FreqAxis
{
    bool log;
    float fMin, fMax;

    float toNorm(float f) const
    {
        if (log)
            return (std::log10(std::max(f, fMin)) - std::log10(fMin)) / (std::log10(fMax) - std::log10(fMin));
        return (f - fMin) / (fMax - fMin);
    }
    float fromNorm(float u) const
    {
        if (log)
            return fMin * std::pow(fMax / fMin, u);
        return fMin + u * (fMax - fMin);
    }
};

// Value of a bin array over the fractional bin range [lo, hi]: max when the range spans
// several bins (keeps narrow peaks visible), linear interpolation when it's narrower than a bin.
float binsToValue(const float* v, size_t n, float lo, float hi)
{
    const float last = float(n - 1);
    lo = std::clamp(lo, 0.0f, last);
    hi = std::clamp(hi, 0.0f, last);
    if (hi - lo < 1.0f)
    {
        const float c = 0.5f * (lo + hi);
        const size_t i0 = size_t(c);
        const size_t i1 = std::min(i0 + 1, n - 1);
        return v[i0] + (v[i1] - v[i0]) * (c - float(i0));
    }
    const size_t a = size_t(lo + 0.5f);
    const size_t b = size_t(hi + 0.5f);
    float m = v[a];
    for (size_t i = a + 1; i <= b; ++i)
        m = std::max(m, v[i]);
    return m;
}

float niceStep(float range, float targetTicks)
{
    const float raw = range / targetTicks;
    const float mag = std::pow(10.0f, std::floor(std::log10(raw)));
    const float norm = raw / mag;
    const float step = norm < 1.5f ? 1.0f : norm < 3.0f ? 2.0f : norm < 7.0f ? 5.0f : 10.0f;
    return step * mag;
}

int decimalsFor(float step)
{
    return step >= 1.0f ? 0 : std::min(4, int(std::ceil(-std::log10(step))));
}

void formatFreq(char* buf, size_t n, float f)
{
    if (f >= 1000.0f)
        std::snprintf(buf, n, "%gk", f / 1000.0f);
    else
        std::snprintf(buf, n, "%g", f);
}

void noteName(char* buf, size_t n, float f)
{
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (f <= 0.0f)
    {
        std::snprintf(buf, n, "-");
        return;
    }
    const float m = 69.0f + 12.0f * std::log2(f / 440.0f);
    const int mi = int(std::lround(m));
    if (mi < 0 || mi > 135)
    {
        std::snprintf(buf, n, "-");
        return;
    }
    std::snprintf(buf, n, "%s%d %+d c", names[mi % 12], mi / 12 - 1, int(std::lround((m - mi) * 100.0f)));
}

inline float toDbfs(float amplitude) { return 20.0f * std::log10(std::max(amplitude, 1e-10f)); }

void drawFreqGrid(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const FreqAxis& axis, ImU32 minor, ImU32 major)
{
    const float w = p1.x - p0.x;
    char label[16];
    auto line = [&](float f, bool isMajor, bool withLabel) {
        const float u = axis.toNorm(f);
        if (u < -1e-4f || u > 1.0001f)
            return;
        const float x = p0.x + u * w;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), isMajor ? major : minor);
        if (withLabel)
        {
            formatFreq(label, sizeof(label), f);
            const ImVec2 ts = ImGui::CalcTextSize(label);
            dl->AddText(ImVec2(std::clamp(x - ts.x * 0.5f, p0.x - 4.0f, p1.x - ts.x + 4.0f), p1.y + 4.0f), COL_TEXT, label);
        }
    };

    if (axis.log)
    {
        for (float decade = 10.0f; decade < axis.fMax; decade *= 10.0f)
            for (int m = 1; m <= 9; ++m)
            {
                const bool labelled = (m == 1 || m == 2 || m == 5);
                line(decade * m, m == 1, labelled);
            }
    }
    else
    {
        const float step = niceStep(axis.fMax - axis.fMin, 10.0f);
        for (float f = std::ceil(axis.fMin / step) * step; f <= axis.fMax + 1.0f; f += step)
            line(f, true, true);
    }
}

void drawValueGrid(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float vMin, float vMax, float targetTicks,
                   const char* suffix, float labelX)
{
    const float step = niceStep(vMax - vMin, targetTicks);
    const int dec = decimalsFor(step);
    char label[24];
    for (float v = std::ceil(vMin / step) * step; v <= vMax + step * 1e-3f; v += step)
    {
        const float y = p1.y - (v - vMin) / (vMax - vMin) * (p1.y - p0.y);
        const bool zero = std::fabs(v) < step * 1e-3f;
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), zero ? COL_GRID_MAJOR : COL_GRID);
        std::snprintf(label, sizeof(label), "%.*f%s", dec, zero ? 0.0f : v, suffix);
        const ImVec2 ts = ImGui::CalcTextSize(label);
        dl->AddText(ImVec2(labelX - ts.x, y - ts.y * 0.5f), COL_TEXT, label);
    }
}

// Reserves `size` in the layout and returns plot rect inside the given margins.
bool beginPlot(const char* id, float left, float right, float top, float bottom, ImVec2& p0, ImVec2& p1, bool& hovered)
{
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < left + right + 40.0f || avail.y < top + bottom + 40.0f)
        return false;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, avail);
    hovered = ImGui::IsItemHovered();
    p0 = ImVec2(std::floor(origin.x + left), std::floor(origin.y + top));
    p1 = ImVec2(std::floor(origin.x + avail.x - right), std::floor(origin.y + avail.y - bottom));
    return true;
}

bool mouseIn(ImVec2 p0, ImVec2 p1)
{
    const ImVec2 m = ImGui::GetIO().MousePos;
    return m.x >= p0.x && m.x < p1.x && m.y >= p0.y && m.y < p1.y;
}

void drawCrosshair(ImDrawList* dl, ImVec2 p0, ImVec2 p1)
{
    const ImVec2 m = ImGui::GetIO().MousePos;
    dl->AddLine(ImVec2(m.x, p0.y), ImVec2(m.x, p1.y), COL_CURSOR);
    dl->AddLine(ImVec2(p0.x, m.y), ImVec2(p1.x, m.y), COL_CURSOR);
}

} // namespace

// =================================================================== Gui

Gui::Gui(const qefirParams& qefParams, uint8_t coreId, const int priority)
    : WorkerThread(coreId, priority, "GuiThread"), _qefParams{qefParams}
{
    for (auto& h : _history)
        h.assign(HISTORY_SIZE, 0.0f);
}

Gui::~Gui()
{
    stop();
}

void Gui::run()
{
    GLFWwindow* window = nullptr;
    if (glfwInit())
        window = glfwCreateWindow(1600, 1000, "Qefir - DSP analysis", nullptr, nullptr);

    if (!window)
    {
        // headless (e.g. ssh without X forwarding): keep the synth running without a GUI
        std::cerr << "GuiThread: cannot create window (DISPLAY not set?), running headless" << std::endl;
        glfwTerminate();
        while (audioRunning && running_)
        {
            drainAnalysisQueue();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    initSpectrogramTexture();

    auto rateStart = std::chrono::steady_clock::now();
    uint64_t rateBlocks = 0;

    while (!glfwWindowShouldClose(window) && audioRunning && running_)
    {
        const auto frameStart = std::chrono::steady_clock::now();
        glfwPollEvents();
        drainAnalysisQueue();

        const double elapsed = std::chrono::duration<double>(frameStart - rateStart).count();
        if (elapsed >= 1.0)
        {
            _blocksPerSec = float((_blocksReceived - rateBlocks) / elapsed);
            rateBlocks = _blocksReceived;
            rateStart = frameStart;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F, false))
            _frozen = !_frozen;
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_R, false))
            g_record = !g_record;

        drawMainMenu();
        updateSpectrogram();   // keep the waterfall running even when its window is hidden
        if (_showScope)
            drawScopeWindow();
        if (_showSpectrum)
        {
            updateSpectrum();
            drawSpectrumWindow();
        }
        if (_showSpectrogram)
            drawSpectrogramWindow();

        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.08f, 0.08f, 0.09f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);

        std::this_thread::sleep_until(frameStart + std::chrono::milliseconds(16)); // cap ~60 FPS if vsync is off
    }

    if (glfwWindowShouldClose(window))
        audioRunning = false;   // closing the window shuts the synth down, same as Ctrl-C

    glDeleteTextures(1, &_sg.texture);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
}

// ------------------------------------------------------------------- history

void Gui::drainAnalysisQueue()
{
    AnalysisFrame frame;
    while (analysisQ.pop(frame))
    {
        ++_blocksReceived;
        if (_frozen)
            continue;
        for (size_t i = 0; i < BLOCK_SIZE; ++i)
        {
            const size_t w = (_written + i) & (HISTORY_SIZE - 1);
            for (size_t ch = 0; ch < NUM_CH; ++ch)
                _history[ch][w] = frame.data[i * ANALYSIS_CHANNELS + ch];
        }
        _written += BLOCK_SIZE;
    }
}

void Gui::copyHistory(size_t ch, uint64_t endIdx, size_t count, float* dst) const
{
    const int64_t start = int64_t(endIdx) - int64_t(count);
    for (size_t i = 0; i < count; ++i)
    {
        const int64_t idx = start + int64_t(i);
        dst[i] = idx < 0 ? 0.0f : sampleAt(ch, uint64_t(idx));
    }
}

void Gui::drawMainMenu()
{
    if (!ImGui::BeginMainMenuBar())
        return;
    if (ImGui::BeginMenu("Windows"))
    {
        ImGui::MenuItem("Oscilloscope", nullptr, &_showScope);
        ImGui::MenuItem("FFT analysis", nullptr, &_showSpectrum);
        ImGui::MenuItem("Spectrogram", nullptr, &_showSpectrogram);
        ImGui::EndMenu();
    }
    ImGui::Separator();

    // recording: g_record can also be toggled by SIGUSR1, so track state from the flag itself
    const bool recording = g_record.load();
    if (recording && !_wasRecording)
        _recStart = std::chrono::steady_clock::now();
    _wasRecording = recording;
    if (recording)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.12f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.20f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.60f, 0.08f, 0.08f, 1.0f));
    }
    if (ImGui::Button(recording ? "Stop recording (R)" : "Record (R)"))
        g_record = !recording;
    if (recording)
        ImGui::PopStyleColor(3);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Records the ALSA output (4 ch, 32-bit PCM) to a new file\nrec_YYYYMMDD_HHMMSS_mmm.wav in the working directory.");
    if (recording)
    {
        const float sec = std::chrono::duration<float>(std::chrono::steady_clock::now() - _recStart).count();
        const bool blink = std::fmod(sec, 1.0f) < 0.5f;
        const ImVec2 c(ImGui::GetCursorScreenPos().x + 7.0f, ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeight() * 0.5f + 1.0f);
        if (blink)
            ImGui::GetWindowDrawList()->AddCircleFilled(c, 5.0f, IM_COL32(240, 50, 50, 255));
        ImGui::Dummy(ImVec2(14.0f, ImGui::GetTextLineHeight()));
        ImGui::Text("%02d:%04.1f  %s", int(sec) / 60, std::fmod(sec, 60.0f), recordingFileName().c_str());
    }
    else
    {
        const std::string last = recordingFileName();
        if (!last.empty())
            ImGui::TextDisabled("saved %s", last.c_str());
    }
    ImGui::Separator();
    ImGui::Checkbox("Freeze (F)", &_frozen);
    ImGui::Separator();
    const float expected = float(_qefParams.sampleRate) / BLOCK_SIZE;
    const bool starving = _blocksPerSec > 0.0f && _blocksPerSec < expected * 0.95f;
    ImGui::TextColored(starving ? ImVec4(1.0f, 0.4f, 0.3f, 1.0f) : ImVec4(0.7f, 0.7f, 0.75f, 1.0f),
                       "%.0f / %.0f blocks/s", _blocksPerSec, expected);
    ImGui::Separator();
    ImGui::TextDisabled("%.1f kHz  |  %.0f fps", _qefParams.sampleRate / 1000.0f, ImGui::GetIO().Framerate);
    ImGui::EndMainMenuBar();
}

// ------------------------------------------------------------------- spectrogram

void Gui::initSpectrogramTexture()
{
    glGenTextures(1, &_sg.texture);
    glBindTexture(GL_TEXTURE_2D, _sg.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);   // rows are a ring; scroll via UVs
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SPEC_TEX_W, SPEC_TEX_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    _sg.dbHistory.assign(size_t(SPEC_TEX_W) * SPEC_TEX_H, -300.0f);
    _sg.rgba.resize(size_t(SPEC_TEX_W) * SPEC_TEX_H);
}

void Gui::clearSpectrogram()
{
    std::fill(_sg.dbHistory.begin(), _sg.dbHistory.end(), -300.0f);
    _sg.writeRow = 0;
    _sg.rowsFilled = 0;
    recolourSpectrogram();
}

void Gui::recolourSpectrogram()
{
    const ColourLut& lut = colourLuts()[_sg.colourmap];
    for (size_t i = 0; i < _sg.dbHistory.size(); ++i)
        _sg.rgba[i] = dbToColour(lut, _sg.dbHistory[i], _sg.dbMin, _sg.dbMax);
    glBindTexture(GL_TEXTURE_2D, _sg.texture);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SPEC_TEX_W, SPEC_TEX_H, GL_RGBA, GL_UNSIGNED_BYTE, _sg.rgba.data());
}

void Gui::rebuildSpectrogramColumns()
{
    const FreqAxis axis{_sg.logFreq, _sg.logFreq ? LOG_F_MIN : 0.0f, _qefParams.sampleRate * 0.5f};
    const float binHz = _sg.fft->binHz();
    _sg.colLo.resize(SPEC_TEX_W);
    _sg.colHi.resize(SPEC_TEX_W);
    for (int c = 0; c < SPEC_TEX_W; ++c)
    {
        _sg.colLo[c] = axis.fromNorm(float(c) / SPEC_TEX_W) / binHz;
        _sg.colHi[c] = axis.fromNorm(float(c + 1) / SPEC_TEX_W) / binHz;
    }
}

void Gui::updateSpectrogram()
{
    auto& s = _sg;
    const size_t n = FFT_SIZES[s.fftSizeIdx];
    const size_t hop = HOP_SIZES[s.hopIdx];

    if (!s.fft || s.fft->size() != n)
    {
        s.fft = std::make_unique<Fft>(_qefParams, n);
        s.frame.resize(n);
        s.db.resize(s.fft->numBins());
        s.columnsDirty = true;
    }
    if (s.columnsDirty)
    {
        rebuildSpectrogramColumns();
        clearSpectrogram();
        s.columnsDirty = false;
        s.coloursDirty = false;
        s.nextEnd = _written;
    }
    else if (s.coloursDirty)
    {
        recolourSpectrogram();
        s.coloursDirty = false;
    }

    if (_written < n)
        return;
    if (s.nextEnd < n)
        s.nextEnd = n;
    if (s.nextEnd + HISTORY_SIZE < _written + n)   // fell out of the history window: skip ahead
        s.nextEnd = _written;

    for (int rows = 0; s.nextEnd <= _written && rows < SPEC_TEX_H; ++rows)
    {
        copyHistory(s.channel, s.nextEnd, n, s.frame.data());
        s.fft->process(s.frame.data(), n, s.db.data(), s.db.size(), {});
        pushSpectrogramRow();
        s.nextEnd += hop;
    }
}

void Gui::pushSpectrogramRow()
{
    auto& s = _sg;
    const ColourLut& lut = colourLuts()[s.colourmap];
    float* row = &s.dbHistory[size_t(s.writeRow) * SPEC_TEX_W];
    uint32_t* px = &s.rgba[size_t(s.writeRow) * SPEC_TEX_W];
    for (int c = 0; c < SPEC_TEX_W; ++c)
    {
        row[c] = binsToValue(s.db.data(), s.db.size(), s.colLo[c], s.colHi[c]);
        px[c] = dbToColour(lut, row[c], s.dbMin, s.dbMax);
    }
    glBindTexture(GL_TEXTURE_2D, s.texture);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, s.writeRow, SPEC_TEX_W, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    s.writeRow = (s.writeRow + 1) % SPEC_TEX_H;
    s.rowsFilled = std::min(s.rowsFilled + 1, SPEC_TEX_H);
}

void Gui::drawSpectrogramWindow()
{
    auto& s = _sg;
    ImGui::SetNextWindowPos(ImVec2(8, 486), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(1584, 506), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Spectrogram##waterfall", &_showSpectrogram))
    {
        ImGui::End();
        return;
    }

    ImGui::SetNextItemWidth(70);
    ImGui::Combo("Channel##sg", &s.channel, CHANNEL_LABELS, IM_ARRAYSIZE(CHANNEL_LABELS));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    ImGui::Combo("FFT##sg", &s.fftSizeIdx, FFT_SIZE_LABELS, IM_ARRAYSIZE(FFT_SIZE_LABELS));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    if (ImGui::Combo("Hop##sg", &s.hopIdx, HOP_LABELS, IM_ARRAYSIZE(HOP_LABELS)))
        s.columnsDirty = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Log freq##sg", &s.logFreq))
        s.columnsDirty = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(95);
    if (ImGui::Combo("Colours##sg", &s.colourmap, COLOURMAP_LABELS, IM_ARRAYSIZE(COLOURMAP_LABELS)))
        s.coloursDirty = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150);
    if (ImGui::DragFloatRange2("Range dBFS##sg", &s.dbMin, &s.dbMax, 0.5f, -160.0f, 20.0f, "%.0f", "%.0f"))
    {
        s.dbMax = std::max(s.dbMax, s.dbMin + 6.0f);
        s.coloursDirty = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear##sg"))
        clearSpectrogram();

    const size_t n = FFT_SIZES[s.fftSizeIdx];
    const float secPerRow = float(HOP_SIZES[s.hopIdx]) / _qefParams.sampleRate;
    const float historySec = secPerRow * SPEC_TEX_H;
    ImGui::SameLine();
    ImGui::TextDisabled("  %.1f Hz/bin  %.1f ms/row  %.1f s", float(_qefParams.sampleRate) / n, secPerRow * 1000.0f, historySec);

    ImVec2 p0, p1;
    bool hovered;
    if (!beginPlot("##sgplot", 52.0f, 74.0f, 4.0f, 22.0f, p0, p1, hovered))
    {
        ImGui::End();
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const FreqAxis axis{s.logFreq, s.logFreq ? LOG_F_MIN : 0.0f, _qefParams.sampleRate * 0.5f};

    // newest row at the top; GL_REPEAT on T lets the ring scroll without copying
    const float v = float(s.writeRow) / SPEC_TEX_H;
    dl->AddImage((ImTextureID)s.texture, p0, p1, ImVec2(0.0f, v), ImVec2(1.0f, v - 1.0f));
    drawFreqGrid(dl, p0, p1, axis, IM_COL32(255, 255, 255, 18), COL_GRID_IMAGE);

    // time axis (seconds ago)
    char label[24];
    const float tStep = niceStep(historySec, 6.0f);
    const int tDec = decimalsFor(tStep);
    for (float t = 0.0f; t <= historySec + 1e-4f; t += tStep)
    {
        const float y = p0.y + t / historySec * (p1.y - p0.y);
        dl->AddLine(ImVec2(p0.x - 4.0f, y), ImVec2(p0.x, y), COL_FRAME);
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), IM_COL32(255, 255, 255, 18));
        std::snprintf(label, sizeof(label), t == 0.0f ? "now" : "-%.*fs", tDec, t);
        const ImVec2 ts = ImGui::CalcTextSize(label);
        dl->AddText(ImVec2(p0.x - 6.0f - ts.x, std::clamp(y - ts.y * 0.5f, p0.y, p1.y - ts.y)), COL_TEXT, label);
    }
    dl->AddRect(p0, p1, COL_FRAME);

    // colour bar
    const ColourLut& lut = colourLuts()[s.colourmap];
    const float cbX0 = p1.x + 10.0f, cbX1 = p1.x + 24.0f;
    const int segs = 64;
    for (int i = 0; i < segs; ++i)
    {
        const float y0 = p0.y + (p1.y - p0.y) * i / segs;
        const float y1 = p0.y + (p1.y - p0.y) * (i + 1) / segs;
        dl->AddRectFilled(ImVec2(cbX0, y0), ImVec2(cbX1, y1 + 1.0f), lut[255 - (i * 255) / (segs - 1)]);
    }
    dl->AddRect(ImVec2(cbX0, p0.y), ImVec2(cbX1, p1.y), COL_FRAME);
    const float dbStep = niceStep(s.dbMax - s.dbMin, 6.0f);
    for (float db = std::ceil(s.dbMin / dbStep) * dbStep; db <= s.dbMax + 1e-3f; db += dbStep)
    {
        const float y = p1.y - (db - s.dbMin) / (s.dbMax - s.dbMin) * (p1.y - p0.y);
        dl->AddLine(ImVec2(cbX1, y), ImVec2(cbX1 + 4.0f, y), COL_FRAME);
        std::snprintf(label, sizeof(label), "%.0f dB", db);
        dl->AddText(ImVec2(cbX1 + 6.0f, y - ImGui::GetTextLineHeight() * 0.5f), COL_TEXT, label);
    }

    if (hovered && mouseIn(p0, p1))
    {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const float u = (m.x - p0.x) / (p1.x - p0.x);
        const int k = std::clamp(int((m.y - p0.y) / (p1.y - p0.y) * SPEC_TEX_H), 0, SPEC_TEX_H - 1);
        const int col = std::clamp(int(u * SPEC_TEX_W), 0, SPEC_TEX_W - 1);
        const int row = ((s.writeRow - 1 - k) % SPEC_TEX_H + SPEC_TEX_H) % SPEC_TEX_H;
        const float f = axis.fromNorm(u);
        drawCrosshair(dl, p0, p1);
        char note[24];
        noteName(note, sizeof(note), f);
        ImGui::BeginTooltip();
        ImGui::Text("%.1f Hz  (%s)", f, note);
        ImGui::Text("-%.2f s", k * secPerRow);
        if (k < s.rowsFilled)
            ImGui::Text("%.1f dBFS", s.dbHistory[size_t(row) * SPEC_TEX_W + col]);
        ImGui::EndTooltip();
    }
    ImGui::End();
}

// ------------------------------------------------------------------- FFT analysis

void Gui::updateSpectrum()
{
    auto& s = _sp;
    const size_t n = FFT_SIZES[s.fftSizeIdx];
    if (!s.fft || s.fft->size() != n)
    {
        s.fft = std::make_unique<Fft>(_qefParams, n);
        const size_t bins = s.fft->numBins();
        s.frame.resize(n);
        s.db.resize(bins);
        s.avgPow.assign(bins, 0.0f);
        s.display.assign(bins, -300.0f);
        s.peak.assign(bins, -300.0f);
        s.avgValid = false;
        s.lastWritten = 0;
    }
    if (_written < n || _written == s.lastWritten)
        return;   // no new audio (frozen or starved)

    const float dt = float(_written - s.lastWritten) / _qefParams.sampleRate;
    s.lastWritten = _written;

    copyHistory(s.channel, _written, n, s.frame.data());
    s.fft->process(s.frame.data(), n, s.db.data(), s.db.size(), {});

    const float tau = AVG_TIMES[s.avgIdx];
    const float a = (tau > 0.0f && s.avgValid) ? std::exp(-dt / tau) : 0.0f;
    for (size_t k = 0; k < s.db.size(); ++k)
    {
        const float p = std::pow(10.0f, s.db[k] * 0.1f);
        s.avgPow[k] = a * s.avgPow[k] + (1.0f - a) * p;   // average in the power domain
        s.display[k] = 10.0f * std::log10(std::max(s.avgPow[k], 1e-30f));
        if (s.peakHold)
            s.peak[k] = std::max(s.peak[k], s.display[k]);
    }
    s.avgValid = true;
}

void Gui::drawSpectrumWindow()
{
    auto& s = _sp;
    ImGui::SetNextWindowPos(ImVec2(802, 28), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(790, 452), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("FFT analysis", &_showSpectrum))
    {
        ImGui::End();
        return;
    }

    auto resetAvg = [&] {
        s.avgValid = false;
        std::fill(s.peak.begin(), s.peak.end(), -300.0f);
    };
    ImGui::SetNextItemWidth(70);
    if (ImGui::Combo("Channel##sp", &s.channel, CHANNEL_LABELS, IM_ARRAYSIZE(CHANNEL_LABELS)))
        resetAvg();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    ImGui::Combo("FFT##sp", &s.fftSizeIdx, FFT_SIZE_LABELS, IM_ARRAYSIZE(FFT_SIZE_LABELS));
    ImGui::SameLine();
    ImGui::Checkbox("Log freq##sp", &s.logFreq);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    ImGui::Combo("Avg##sp", &s.avgIdx, AVG_LABELS, IM_ARRAYSIZE(AVG_LABELS));
    ImGui::SameLine();
    if (ImGui::Checkbox("Peak hold##sp", &s.peakHold) && s.peakHold)
        std::fill(s.peak.begin(), s.peak.end(), -300.0f);
    ImGui::SameLine();
    if (ImGui::Button("Reset##sp"))
        resetAvg();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130);
    if (ImGui::DragFloatRange2("dBFS##sp", &s.dbMin, &s.dbMax, 0.5f, -180.0f, 30.0f, "%.0f", "%.0f"))
        s.dbMax = std::max(s.dbMax, s.dbMin + 6.0f);

    if (!s.fft || s.display.empty())
    {
        ImGui::End();
        return;
    }
    const float binHz = s.fft->binHz();
    const FreqAxis axis{s.logFreq, s.logFreq ? LOG_F_MIN : 0.0f, _qefParams.sampleRate * 0.5f};

    // dominant peak, refined by parabolic interpolation on the dB curve
    const size_t nBins = s.display.size();
    size_t kMax = std::max<size_t>(1, size_t(std::ceil(axis.fMin / binHz)));
    for (size_t k = kMax + 1; k + 1 < nBins; ++k)
        if (s.display[k] > s.display[kMax])
            kMax = k;
    float peakHz = kMax * binHz, peakDb = s.display[kMax];
    if (kMax > 0 && kMax + 1 < nBins)
    {
        const float a = s.display[kMax - 1], b = s.display[kMax], c = s.display[kMax + 1];
        const float denom = a - 2.0f * b + c;
        if (std::fabs(denom) > 1e-9f)
        {
            const float d = std::clamp(0.5f * (a - c) / denom, -0.5f, 0.5f);
            peakHz = (kMax + d) * binHz;
            peakDb = b - 0.25f * (a - c) * d;
        }
    }
    char note[24];
    noteName(note, sizeof(note), peakHz);
    ImGui::Text("Peak: %.2f Hz  (%s)   %.1f dBFS", peakHz, note, peakDb);
    ImGui::SameLine();
    ImGui::TextDisabled("   %.2f Hz/bin, Hann", binHz);

    ImVec2 p0, p1;
    bool hovered;
    if (!beginPlot("##spplot", 44.0f, 12.0f, 6.0f, 22.0f, p0, p1, hovered))
    {
        ImGui::End();
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, COL_BG);
    drawValueGrid(dl, p0, p1, s.dbMin, s.dbMax, 8.0f, "", p0.x - 6.0f);
    drawFreqGrid(dl, p0, p1, axis, COL_GRID, COL_GRID_MAJOR);

    const float w = p1.x - p0.x, h = p1.y - p0.y;
    auto dbToY = [&](float db) { return p1.y - std::clamp((db - s.dbMin) / (s.dbMax - s.dbMin), 0.0f, 1.0f) * h; };
    const int pw = int(w);
    auto curve = [&](const std::vector<float>& data, ImU32 colour, float thickness, bool fill) {
        std::vector<ImVec2> pts(pw);
        for (int x = 0; x < pw; ++x)
        {
            const float lo = axis.fromNorm(float(x) / pw) / binHz;
            const float hi = axis.fromNorm(float(x + 1) / pw) / binHz;
            pts[x] = ImVec2(p0.x + x + 0.5f, dbToY(binsToValue(data.data(), data.size(), lo, hi)));
        }
        if (fill)
        {
            const ImU32 fillCol = (colour & 0x00FFFFFF) | (40u << 24);
            for (const ImVec2& p : pts)
                dl->AddLine(p, ImVec2(p.x, p1.y), fillCol);
        }
        dl->AddPolyline(pts.data(), pw, colour, ImDrawFlags_None, thickness);
    };

    dl->PushClipRect(p0, p1, true);
    curve(s.display, CHANNEL_COLOURS[s.channel], 1.5f, true);
    if (s.peakHold)
        curve(s.peak, COL_PEAK, 1.0f, false);
    const float px = p0.x + axis.toNorm(peakHz) * w, py = dbToY(peakDb);
    dl->AddTriangleFilled(ImVec2(px, py - 3.0f), ImVec2(px - 5.0f, py - 12.0f), ImVec2(px + 5.0f, py - 12.0f), COL_PEAK);
    dl->PopClipRect();
    dl->AddRect(p0, p1, COL_FRAME);

    if (hovered && mouseIn(p0, p1))
    {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const float u0 = (m.x - p0.x) / w;
        const float f = axis.fromNorm(u0);
        const float lvl = binsToValue(s.display.data(), nBins, axis.fromNorm(std::floor(m.x - p0.x) / w) / binHz,
                                      axis.fromNorm(std::floor(m.x - p0.x + 1.0f) / w) / binHz);
        drawCrosshair(dl, p0, p1);
        noteName(note, sizeof(note), f);
        ImGui::BeginTooltip();
        ImGui::Text("%.1f Hz  (%s)", f, note);
        ImGui::Text("curve %.1f dBFS", lvl);
        ImGui::Text("cursor %.1f dB", s.dbMax - (m.y - p0.y) / h * (s.dbMax - s.dbMin));
        ImGui::EndTooltip();
    }
    ImGui::End();
}

// ------------------------------------------------------------------- oscilloscope

void Gui::drawScopeWindow()
{
    auto& s = _sc;
    ImGui::SetNextWindowPos(ImVec2(8, 28), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(790, 452), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Oscilloscope", &_showScope))
    {
        ImGui::End();
        return;
    }

    for (size_t ch = 0; ch < NUM_CH; ++ch)
    {
        ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::ColorConvertU32ToFloat4(CHANNEL_COLOURS[ch]));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(CHANNEL_COLOURS[ch]));
        ImGui::Checkbox(CHANNEL_LABELS[ch], &s.show[ch]);
        ImGui::PopStyleColor(2);
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(140);
    ImGui::SliderFloat("Span", &s.spanMs, 0.5f, 1000.0f, "%.1f ms", ImGuiSliderFlags_Logarithmic);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::SliderFloat("Y", &s.yRange, 0.01f, 2.0f, "+/-%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::Checkbox("Trigger", &s.trigger);
    ImGui::SameLine();
    ImGui::BeginDisabled(!s.trigger);
    ImGui::SetNextItemWidth(70);
    ImGui::Combo("on##trig", &s.trigChannel, CHANNEL_LABELS, IM_ARRAYSIZE(CHANNEL_LABELS));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140);
    ImGui::SliderFloat("Level", &s.trigLevel, -1.0f, 1.0f, "%.3f");
    ImGui::EndDisabled();

    const float sr = float(_qefParams.sampleRate);
    const uint64_t span = std::clamp<uint64_t>(uint64_t(s.spanMs * sr / 1000.0f), 8, HISTORY_SIZE / 2);
    if (_written < span + 1)
    {
        ImGui::TextDisabled("waiting for audio...");
        ImGui::End();
        return;
    }

    // rising-edge trigger: most recent crossing that still leaves a full span to the right
    uint64_t start = _written - span;
    uint64_t pre = 0;
    bool triggered = false;
    if (s.trigger)
    {
        pre = span / 10;
        const uint64_t latest = _written - span + pre;
        const uint64_t oldest = std::max<uint64_t>(_written > HISTORY_SIZE ? _written - HISTORY_SIZE + 1 : 1, pre);
        const uint64_t searchLen = std::max<uint64_t>(span * 2, uint64_t(sr / 20.0f));
        const uint64_t earliest = std::max<uint64_t>(oldest, latest > searchLen ? latest - searchLen : 0);
        for (uint64_t t = latest; t >= earliest && t > 0; --t)
        {
            const float a = sampleAt(s.trigChannel, t - 1), b = sampleAt(s.trigChannel, t);
            if (a < s.trigLevel && b >= s.trigLevel)
            {
                start = t - pre;
                triggered = true;
                break;
            }
        }
        if (!triggered)
            pre = 0;
    }

    // per-channel stats over the displayed span
    for (size_t ch = 0; ch < NUM_CH; ++ch)
    {
        if (!s.show[ch])
            continue;
        float peak = 0.0f;
        double sum = 0.0, sumSq = 0.0;
        for (uint64_t i = start; i < start + span; ++i)
        {
            const float x = sampleAt(ch, i);
            peak = std::max(peak, std::fabs(x));
            sum += x;
            sumSq += double(x) * x;
        }
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(CHANNEL_COLOURS[ch]), "%s", CHANNEL_LABELS[ch]);
        ImGui::SameLine();
        ImGui::Text("peak %6.1f dBFS  rms %6.1f dBFS  dc %+.4f", toDbfs(peak), toDbfs(float(std::sqrt(sumSq / span))), sum / span);
        if (peak >= 1.0f)
        {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "CLIP");
        }
        ImGui::SameLine(0.0f, 24.0f);
    }
    ImGui::TextColored(triggered ? ImVec4(0.5f, 0.9f, 0.5f, 1.0f) : ImVec4(0.6f, 0.6f, 0.65f, 1.0f),
                       "%s", s.trigger ? (triggered ? "Trig'd" : "Auto") : "Free run");

    ImVec2 p0, p1;
    bool hovered;
    if (!beginPlot("##scplot", 44.0f, 12.0f, 6.0f, 22.0f, p0, p1, hovered))
    {
        ImGui::End();
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = p1.x - p0.x, h = p1.y - p0.y;
    auto valToY = [&](float v) { return p0.y + (1.0f - (v + s.yRange) / (2.0f * s.yRange)) * h; };

    dl->AddRectFilled(p0, p1, COL_BG);
    drawValueGrid(dl, p0, p1, -s.yRange, s.yRange, 8.0f, "", p0.x - 6.0f);

    // time grid, ms relative to the trigger point
    const float spanMsReal = span * 1000.0f / sr;
    const float preMs = pre * 1000.0f / sr;
    const float tStep = niceStep(spanMsReal, 10.0f);
    const int tDec = decimalsFor(tStep);
    char label[24];
    for (float t = std::ceil(-preMs / tStep) * tStep; t <= spanMsReal - preMs + 1e-4f; t += tStep)
    {
        const float x = p0.x + (t + preMs) / spanMsReal * w;
        const bool zero = std::fabs(t) < tStep * 1e-3f;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), zero && triggered ? COL_GRID_MAJOR : COL_GRID);
        std::snprintf(label, sizeof(label), "%.*f", tDec, zero ? 0.0f : t);
        const ImVec2 ts = ImGui::CalcTextSize(label);
        dl->AddText(ImVec2(std::clamp(x - ts.x * 0.5f, p0.x - 4.0f, p1.x - ts.x + 4.0f), p1.y + 4.0f), COL_TEXT, label);
    }
    dl->AddText(ImVec2(p1.x - ImGui::CalcTextSize("ms").x - 2.0f, p0.y + 2.0f), COL_TEXT, "ms");

    dl->PushClipRect(p0, p1, true);
    if (s.yRange > 1.0f)
    {
        dl->AddLine(ImVec2(p0.x, valToY(1.0f)), ImVec2(p1.x, valToY(1.0f)), COL_CLIP);
        dl->AddLine(ImVec2(p0.x, valToY(-1.0f)), ImVec2(p1.x, valToY(-1.0f)), COL_CLIP);
    }
    if (s.trigger)
        dl->AddLine(ImVec2(p0.x, valToY(s.trigLevel)), ImVec2(p0.x + 10.0f, valToY(s.trigLevel)), COL_TRIGGER, 3.0f);

    const int pw = std::max(1, int(w));
    std::vector<ImVec2> pts;
    for (size_t ch = 0; ch < NUM_CH; ++ch)
    {
        if (!s.show[ch])
            continue;
        const ImU32 col = CHANNEL_COLOURS[ch];
        if (span <= uint64_t(pw) * 2)
        {
            pts.resize(span);
            for (uint64_t i = 0; i < span; ++i)
                pts[i] = ImVec2(p0.x + float(i) / float(span - 1) * w, valToY(sampleAt(ch, start + i)));
            dl->AddPolyline(pts.data(), int(span), col, ImDrawFlags_None, 1.5f);
        }
        else
        {
            // min/max envelope per pixel column
            float prevMin = 0.0f, prevMax = 0.0f;
            for (int x = 0; x < pw; ++x)
            {
                const uint64_t i0 = start + span * x / pw;
                const uint64_t i1 = std::max(i0 + 1, start + span * (x + 1) / pw);
                float mn = sampleAt(ch, i0), mx = mn;
                for (uint64_t i = i0 + 1; i < i1; ++i)
                {
                    const float v = sampleAt(ch, i);
                    mn = std::min(mn, v);
                    mx = std::max(mx, v);
                }
                if (x > 0)   // connect to neighbouring column so steep edges stay continuous
                {
                    mn = std::min(mn, prevMax);
                    mx = std::max(mx, prevMin);
                }
                prevMin = mn;
                prevMax = mx;
                const float xx = p0.x + x + 0.5f;
                dl->AddLine(ImVec2(xx, valToY(mx)), ImVec2(xx, valToY(mn) + 1.0f), col);
            }
        }
    }
    dl->PopClipRect();
    dl->AddRect(p0, p1, COL_FRAME);

    if (hovered && mouseIn(p0, p1))
    {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const uint64_t idx = start + std::min<uint64_t>(span - 1, uint64_t((m.x - p0.x) / w * span));
        drawCrosshair(dl, p0, p1);
        ImGui::BeginTooltip();
        ImGui::Text("%.3f ms", (float(idx - start) - float(pre)) * 1000.0f / sr);
        for (size_t ch = 0; ch < NUM_CH; ++ch)
            if (s.show[ch])
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(CHANNEL_COLOURS[ch]), "%s  %+.4f", CHANNEL_LABELS[ch], sampleAt(ch, idx));
        ImGui::Text("cursor %+.4f", s.yRange - (m.y - p0.y) / h * 2.0f * s.yRange);
        ImGui::EndTooltip();
    }
    ImGui::End();
}
