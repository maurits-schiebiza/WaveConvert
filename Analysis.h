#pragma once
#include <juce_dsp/juce_dsp.h>
#include <numeric>

// Analyse a central excerpt on the import worker. Keep the estimates stable while trimming.
static String estimateTrack(const Buf &audio, double sr, const std::atomic<bool> &cancel) {
    int length = jmin(audio.getNumSamples(), int(sr * 60)), start = (audio.getNumSamples() - length) / 2;
    String bpm = "--", key = "--";
    int hop = jmax(1, roundToInt(sr / 200.0));
    std::vector<double> onset;
    double prev = 0;
    for (int i = start; i + hop <= start + length; i += hop) {
        double power = 0;
        for (int ch = 0; ch < audio.getNumChannels(); ++ch) {
            auto p = audio.getReadPointer(ch, i);
            for (int j = 0; j < hop; ++j)
                power += p[j] * p[j];
        }
        double level = std::log1p(1000 * power / hop);
        onset.push_back(jmax(0., level - prev));
        prev = level;
    }
    if (length >= sr * 5) {
        double mean = std::accumulate(onset.begin(), onset.end(), 0.) / onset.size();
        for (auto &x : onset)
            x -= mean;
        double best = .12;
        for (int lag = int(sr * 60 / (hop * 190)); lag <= sr * 60 / (hop * 65); ++lag) {
            if (lag < 1)
                continue;
            double sum = 0, left = 0, right = 0;
            for (int i = lag; i < (int)onset.size(); ++i) {
                double x = onset[i], y = onset[i - lag];
                sum += x * y;
                left += x * x;
                right += y * y;
            }
            double tempo = sr * 60 / (hop * lag);
            double score =
                sum / std::sqrt(left * right + 1e-12) * std::pow(.88, std::abs(std::log2(tempo / 120)));
            if (score > best) {
                best = score;
                bpm = String(roundToInt(tempo));
            }
        }
    }
    constexpr int n = 8192;
    dsp::FFT fft(13);
    dsp::WindowingFunction<float> window(n, dsp::WindowingFunction<float>::hann);
    std::vector<float> v(2 * n);
    double chroma[12]{};
    for (int i = start; i + n <= start + length && !cancel; i += jmax(n / 2, int(sr * .12))) {
        std::fill(v.begin(), v.end(), 0.f);
        for (int c = 0; c < audio.getNumChannels(); ++c)
            FloatVectorOperations::add(v.data(), audio.getReadPointer(c, i), n);
        window.multiplyWithWindowingTable(v.data(), n);
        fft.performFrequencyOnlyForwardTransform(v.data(), true);
        for (int k = 2; k < n / 2 - 1; ++k) {
            double f = k * sr / n;
            if (f > 1800)
                break;
            if (f < 60 || v[k] < .02f || v[k] <= v[k - 1] || v[k] <= v[k + 1])
                continue;
            double offset = .5 * (v[k - 1] - v[k + 1]) / (v[k - 1] - 2 * v[k] + v[k + 1]);
            int note = roundToInt(69 + 12 * std::log2((k + offset) * sr / (n * 440.)));
            chroma[note % 12] += std::sqrt(v[k]);
        }
    }
    const double profiles[][12] = {{6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88},
                                   {6.33, 2.68, 3.52, 5.38, 2.6, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17}};
    const char *names[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    double avg = std::accumulate(chroma, chroma + 12, 0.) / 12, best = .45;
    for (int mode = 0; mode < 2; ++mode)
        for (int root = 0; root < 12; ++root) {
            auto p = profiles[mode];
            double m = std::accumulate(p, p + 12, 0.) / 12;
            double dot = 0, x2 = 0, y2 = 0;
            for (int j = 0; j < 12; ++j) {
                double x = chroma[(root + j) % 12] - avg, y = p[j] - m;
                dot += x * y;
                x2 += x * x;
                y2 += y * y;
            }
            double score = dot / std::sqrt(x2 * y2 + 1e-12);
            if (score > best) {
                best = score;
                key = String(names[root]) + (mode ? " min" : " maj");
            }
        }
    return "Est.  " + bpm + " BPM    /    " + key;
}
