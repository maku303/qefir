#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>
#include "workerThread.h"
#include "qefir.h"

class Fft;

// ImGui analysis front-end. Drains the DSP analysis tap (analysisQ) into a per-lane sample
// history and draws three windows from it: oscilloscope, FFT spectrum and scrolling spectrogram.
// All analysis (FFTs included) runs on this thread, never on the DSP thread.
class Gui : public WorkerThread
{
public:
    Gui(const qefirParams& qefParams, uint8_t coreId, const int priority);
    ~Gui();
    void run() override;

private:
    static constexpr size_t NUM_CH = 4;
    static constexpr size_t HISTORY_SIZE = 1 << 16;  // samples per lane (~1.37 s @ 48 kHz), power of 2
    static constexpr int SPEC_TEX_W = 1024;          // spectrogram frequency columns
    static constexpr int SPEC_TEX_H = 512;           // spectrogram time rows

    // sample history
    void drainAnalysisQueue();
    float sampleAt(size_t ch, uint64_t idx) const { return _history[ch][idx & (HISTORY_SIZE - 1)]; }
    void copyHistory(size_t ch, uint64_t endIdx, size_t count, float* dst) const;

    void drawMainMenu();

    // spectrogram
    void initSpectrogramTexture();
    void updateSpectrogram();
    void rebuildSpectrogramColumns();
    void pushSpectrogramRow();
    void recolourSpectrogram();
    void clearSpectrogram();
    void drawSpectrogramWindow();

    // FFT analysis
    void updateSpectrum();
    void drawSpectrumWindow();

    // time domain
    void drawScopeWindow();

    const qefirParams _qefParams;
    std::array<std::vector<float>, NUM_CH> _history;
    uint64_t _written{0};        // total samples appended per lane
    bool _frozen{false};
    bool _wasRecording{false};
    std::chrono::steady_clock::time_point _recStart;
    uint64_t _blocksReceived{0};
    float _blocksPerSec{0.0f};

    bool _showScope{true};
    bool _showSpectrum{true};
    bool _showSpectrogram{true};

    struct SpectrogramState {
        int channel = 0;
        int fftSizeIdx = 2;
        int hopIdx = 2;
        bool logFreq = true;
        int colourmap = 0;
        float dbMin = -110.0f;
        float dbMax = 0.0f;
        std::unique_ptr<Fft> fft;
        std::vector<float> frame, db;
        std::vector<float> colLo, colHi;   // fractional FFT bin range per texture column
        std::vector<float> dbHistory;      // SPEC_TEX_W * SPEC_TEX_H, row-major, ring over rows
        std::vector<uint32_t> rgba;
        uint64_t nextEnd = 0;              // history index where the next FFT window ends
        int writeRow = 0;
        int rowsFilled = 0;
        unsigned int texture = 0;
        bool columnsDirty = true;
        bool coloursDirty = false;
    } _sg;

    struct SpectrumState {
        int channel = 0;
        int fftSizeIdx = 4;
        bool logFreq = true;
        int avgIdx = 1;
        bool peakHold = false;
        float dbMin = -120.0f;
        float dbMax = 6.0f;
        std::unique_ptr<Fft> fft;
        std::vector<float> frame, db, avgPow, display, peak;
        bool avgValid = false;
        uint64_t lastWritten = 0;
    } _sp;

    struct ScopeState {
        bool show[NUM_CH] = {true, false, false, false};
        float spanMs = 10.0f;
        float yRange = 1.1f;
        bool trigger = true;
        int trigChannel = 0;
        float trigLevel = 0.0f;
    } _sc;
};
