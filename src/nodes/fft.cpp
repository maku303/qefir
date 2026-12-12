#include <cmath>
#include "qefir.h"
#include "node.h"
#include "fft.h"

using namespace std;

Fft::Fft(const qefirParams qefParams) : ProcessNode{qefParams},
                                                    _nPointFft{NUM_OF_FFT_POINTS}
{
    // --- input / output buffers ---
    _input  = (float*)pffft_aligned_malloc(_nPointFft * sizeof(float));
    _output = (float*)pffft_aligned_malloc(_nPointFft * sizeof(float));
    _work   = (float*)pffft_aligned_malloc(_nPointFft * sizeof(float));

    // --- setup FFT ---
    _setup = pffft_new_setup(_nPointFft, PFFFT_REAL);

}

Fft::~Fft()
{
    // --- cleanup ---
    pffft_destroy_setup(_setup);
    pffft_aligned_free(_input);
    pffft_aligned_free(_output);
    pffft_aligned_free(_work);
}

void Fft::process(const float* input, const size_t inputSize, float* output, const size_t outputSize, std::vector<MidiEvent> ev)
{
    memcpy(_input,input,inputSize * sizeof(float));

    // --- FFT forward ---
    pffft_transform_ordered(_setup, _input, _output, _work, PFFFT_FORWARD);

    memcpy(output,_output,outputSize * sizeof(float));
}