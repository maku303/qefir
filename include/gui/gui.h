#include "workerThread.h"

class Gui : public WorkerThread
{
public:
    Gui(uint8_t coreId, const int priority);
    ~Gui();
    void run() override;
    void updateSpectrogram(const float* fft);
    void DrawSpectrum(const std::vector<float>& freqHz, const std::vector<float>& magnitudeDb);
};
