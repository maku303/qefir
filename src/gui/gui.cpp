#include <GLFW/glfw3.h>
#include <cmath>
#include <algorithm>
#include "gui.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
//#include "implot.h"
#include "queue.h"


extern std::atomic<bool> audioRunning;
extern SPSCQueue<FFTFrame, 64> fftAnal;

GLuint texture_id;
int width = 1024;   // FFT bins
int height = 256;  // historia czasu
int write_row = 0;

Gui::Gui(uint8_t coreId, const int priority): WorkerThread(coreId, priority, "GuiThread")
{

}

Gui::~Gui()
{
    stop();
}

void Gui::run()
{
    glfwInit();

    GLFWwindow* window = glfwCreateWindow(800, 600, "DSP Debug", NULL, NULL);
    glfwMakeContextCurrent(window);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");
    glfwSwapInterval(1);

    //-----------------fft

    glGenTextures(1, &texture_id);
    glBindTexture(GL_TEXTURE_2D, texture_id);

    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_R32F,           // 1 kanał float (idealne dla FFT)
        width,
        height,
        0,
        GL_RED,
        GL_FLOAT,
        nullptr
    );

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    //-----------------fft

    while (!glfwWindowShouldClose(window) && audioRunning)
    {
        glfwPollEvents();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        ImGui::Begin("Spectrogram");
        ImGui::Text("Spectrogram");
        ImGui::End();

        FFTFrame item;
        fftAnal.pop(item);
        updateSpectrogram(item.bins);
        ImGui::Image((void*)(intptr_t)texture_id, ImVec2(1024,256));

        ImGui::Render();

        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClear(GL_COLOR_BUFFER_BIT);

        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
        std::this_thread::sleep_for(std::chrono::milliseconds(16)); // ~60 FPS
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();
}

void Gui::updateSpectrogram(const float* fft)
{
    glBindTexture(GL_TEXTURE_2D, texture_id);
    const size_t fftAbsNum = width / 2;
    float fftAbs[fftAbsNum];

    //TODO: transofrm to SIMD
    for (size_t i=0; i < fftAbsNum; i++)
    {
        fftAbs[i] = sqrt(fft[2*i]*fft[2*i] + fft[2*i+1]*fft[2*i+1]);
    }

    // wpisz jedną linię (row)
    glTexSubImage2D(
        GL_TEXTURE_2D,
        0,
        0,              // x offset
        write_row,      // y offset
        width/2,
        1,              // jedna linia
        GL_RED,
        GL_FLOAT,
        fftAbs
    );

    write_row = (write_row + 1) % height;
}

void DrawSpectrum(
    const std::vector<float>& freqHz,
    const std::vector<float>& magnitudeDb)
{
    if (freqHz.empty() ||
        freqHz.size() != magnitudeDb.size())
        return;

    const float fMin = 20.0f;
    const float fMax = 20000.0f;

    const float dbMin = -120.0f;
    const float dbMax = 0.0f;

    // Marginesy na etykiety osi.
    const float leftMargin = 55.0f;
    const float rightMargin = 15.0f;
    const float topMargin = 10.0f;
    const float bottomMargin = 30.0f;

    ImGui::Begin("Spectrum");

    const ImVec2 canvasSize = ImGui::GetContentRegionAvail();

    if (canvasSize.x <= leftMargin + rightMargin ||
        canvasSize.y <= topMargin + bottomMargin)
    {
        ImGui::End();
        return;
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();

    const ImVec2 origin = ImGui::GetCursorScreenPos();

    const float plotX = origin.x + leftMargin;
    const float plotY = origin.y + topMargin;

    const float plotW = canvasSize.x - leftMargin - rightMargin;
    const float plotH = canvasSize.y - topMargin - bottomMargin;

    const float logMin = std::log10(fMin);
    const float logMax = std::log10(fMax);

    // Częstotliwość -> współrzędna X.
    auto toX = [&](float freq)
    {
        freq = std::clamp(freq, fMin, fMax);

        return plotX + plotW *
            (std::log10(freq) - logMin) /
            (logMax - logMin);
    };

    // dB -> współrzędna Y.
    auto toY = [&](float db)
    {
        db = std::clamp(db, dbMin, dbMax);

        return plotY + plotH *
            (dbMax - db) / (dbMax - dbMin);
    };

    const ImU32 gridColor =
        IM_COL32(75, 75, 75, 255);

    const ImU32 textColor =
        IM_COL32(200, 200, 200, 255);

    const ImU32 curveColor =
        IM_COL32(80, 220, 140, 255);

    // Tło wykresu.
    drawList->AddRectFilled(
        ImVec2(plotX, plotY),
        ImVec2(plotX + plotW, plotY + plotH),
        IM_COL32(25, 25, 25, 255));

    // Linie poziome: amplituda w dB.
    for (int db = 0; db >= -120; db -= 20)
    {
        const float y = toY(static_cast<float>(db));

        drawList->AddLine(
            ImVec2(plotX, y),
            ImVec2(plotX + plotW, y),
            gridColor);

        char label[16];
        std::snprintf(label, sizeof(label), "%d", db);

        drawList->AddText(
            ImVec2(origin.x, y - 7.0f),
            textColor,
            label);
    }

    // Linie pionowe: częstotliwość logarytmiczna.
    const float frequencies[] = {
        20.0f, 50.0f, 100.0f, 200.0f,
        500.0f, 1000.0f, 2000.0f,
        5000.0f, 10000.0f, 20000.0f
    };

    for (float freq : frequencies)
    {
        const float x = toX(freq);

        drawList->AddLine(
            ImVec2(x, plotY),
            ImVec2(x, plotY + plotH),
            gridColor);

        char label[16];

        if (freq >= 1000.0f)
            std::snprintf(label, sizeof(label),
                          "%.0fk", freq / 1000.0f);
        else
            std::snprintf(label, sizeof(label),
                          "%.0f", freq);

        const ImVec2 textSize = ImGui::CalcTextSize(label);

        drawList->AddText(
            ImVec2(x - textSize.x * 0.5f,
                   plotY + plotH + 5.0f),
            textColor,
            label);
    }

    // Rysowanie krzywej FFT.
    // Ograniczenie do obszaru wykresu.
    drawList->PushClipRect(
        ImVec2(plotX, plotY),
        ImVec2(plotX + plotW, plotY + plotH),
        true);

    for (size_t i = 1; i < freqHz.size(); ++i)
    {
        if (freqHz[i - 1] <= 0.0f ||
            freqHz[i] <= 0.0f)
            continue;

        // Pomijamy punkty poza zakresem częstotliwości.
        if (freqHz[i - 1] < fMin ||
            freqHz[i] > fMax)
            continue;

        drawList->AddLine(
            ImVec2(toX(freqHz[i - 1]),
                   toY(magnitudeDb[i - 1])),
            ImVec2(toX(freqHz[i]),
                   toY(magnitudeDb[i])),
            curveColor,
            1.5f);
    }

    drawList->PopClipRect();

    // Ramka wykresu.
    drawList->AddRect(
        ImVec2(plotX, plotY),
        ImVec2(plotX + plotW, plotY + plotH),
        IM_COL32(160, 160, 160, 255));

    // Rezerwujemy miejsce w układzie ImGui.
    ImGui::Dummy(canvasSize);

    ImGui::End();
}

