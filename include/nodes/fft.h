#include <arm_neon.h>
#include "node.h"

extern "C" {
#include "externals/pffft/include/pffft/pffft.h"
}

class Fft : public ProcessNode
{
    public:
    Fft(const qefirParams qefParams);
    ~Fft();
    void process(const float* input, const size_t inputSize, float* output, const size_t outputSize, std::vector<MidiEvent> ev) override;
    private:
    const size_t _nPointFft;
    float* _input;
    float* _output;
    float* _work;
    PFFFT_Setup* _setup;
};