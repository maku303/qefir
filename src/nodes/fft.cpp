#include <algorithm>
#include <cmath>
#include "qefir.h"
#include "node.h"
#include "fft.h"

Fft::Fft(const qefirParams qefParams, size_t nPoints) : ProcessNode{qefParams},
                                                        _nPointFft{nPoints}
{
    _input  = (float*)pffft_aligned_malloc(_nPointFft * sizeof(float));
    _output = (float*)pffft_aligned_malloc(_nPointFft * sizeof(float));
    _work   = (float*)pffft_aligned_malloc(_nPointFft * sizeof(float));
    _window = (float*)pffft_aligned_malloc(_nPointFft * sizeof(float));

    // periodic Hann window
    double sum = 0.0;
    for (size_t i = 0; i < _nPointFft; ++i)
    {
        _window[i] = 0.5f - 0.5f * std::cos(2.0 * M_PI * i / _nPointFft);
        sum += _window[i];
    }
    _ampScale = static_cast<float>(2.0 / sum);

    _setup = pffft_new_setup(_nPointFft, PFFFT_REAL);
}

Fft::~Fft()
{
    pffft_destroy_setup(_setup);
    pffft_aligned_free(_input);
    pffft_aligned_free(_output);
    pffft_aligned_free(_work);
    pffft_aligned_free(_window);
}

void Fft::process(const float* input, const size_t inputSize, float* output, const size_t outputSize, std::vector<MidiEvent> ev)
{
    const size_t n = std::min(inputSize, _nPointFft);
    for (size_t i = 0; i < n; ++i)
        _input[i] = input[i] * _window[i];
    std::fill(_input + n, _input + _nPointFft, 0.0f);

    pffft_transform_ordered(_setup, _input, _output, _work, PFFFT_FORWARD);

    // ordered real output: [DC, Nyquist, re1, im1, re2, im2, ...]
    auto toDb = [](float amplitude) { return 20.0f * std::log10(std::max(amplitude, 1e-10f)); };

    const size_t half = _nPointFft / 2;
    const size_t nBins = std::min(outputSize, numBins());
    if (nBins == 0)
        return;

    output[0] = toDb(std::fabs(_output[0]) * _ampScale * 0.5f);
    for (size_t k = 1; k < std::min(nBins, half); ++k)
    {
        const float re = _output[2 * k];
        const float im = _output[2 * k + 1];
        output[k] = toDb(std::sqrt(re * re + im * im) * _ampScale);
    }
    if (nBins > half)
        output[half] = toDb(std::fabs(_output[1]) * _ampScale * 0.5f);
}
