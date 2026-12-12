#pragma once
#include "node.h"

extern "C" {
#include "externals/pffft/include/pffft/pffft.h"
}

// Magnitude-spectrum analyser.
// process(): input  = nPoints mono time-domain samples (fewer are zero-padded),
//            output = up to nPoints/2 + 1 bin magnitudes in dBFS.
// A Hann window is applied; levels are normalised so a full-scale sine reads 0 dBFS.
class Fft : public ProcessNode
{
public:
    explicit Fft(const qefirParams qefParams, size_t nPoints = NUM_OF_FFT_POINTS);
    ~Fft();
    Fft(const Fft&) = delete;
    Fft& operator=(const Fft&) = delete;

    void process(const float* input, const size_t inputSize, float* output, const size_t outputSize, std::vector<MidiEvent> ev) override;

    size_t size() const { return _nPointFft; }
    size_t numBins() const { return _nPointFft / 2 + 1; }
    float binHz() const { return static_cast<float>(qefParams.sampleRate) / _nPointFft; }

private:
    const size_t _nPointFft;
    float* _input;
    float* _output;
    float* _work;
    float* _window;
    float _ampScale;   // 2 / sum(window): bin magnitude -> sine amplitude
    PFFFT_Setup* _setup;
};
