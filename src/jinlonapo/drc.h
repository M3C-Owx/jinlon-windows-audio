/*
 * drc.h - Exact ChromeOS Bang & Olufsen (HP Elite c1030 / Jinlon) Speaker DSP Chain
 * Ported directly from ChromeOS recovery image:
 *   /etc/cras/jinlon/dsp.ini     ([drc] -> [eq2])
 *   /etc/cras/jinlon/sof-rt5682  ([Speaker] db_at_100 = -450 -> -4.5 dB)
 *
 * Signal flow (1:1 with ChromeOS CRAS):
 *   1) 3-band Linkwitz-Riley 4th-order DRC (400 Hz / 1000 Hz) with WebKit/CRAS
 *      auto-makeup normalization and per-band boost.
 *   2) 8-stage stereo B&O speaker EQ (150 Hz HPF + surgical chassis resonance
 *      notches at 590, 850, 1870, 2800, 10700 Hz + air at 4800/6750 Hz).
 *   3) -4.5 dB factory master trim (db_at_100 = -450) + brickwall safety limiter.
 *
 * Zero heap allocations, real-time safe for audiodg.exe APOProcess.
 */
#pragma once

#include <cmath>
#include <cstring>

namespace jinlon {

static constexpr float kPi = 3.14159265358979323846f;

struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1 = 0.0f, z2 = 0.0f;

    void Reset() { z1 = z2 = 0.0f; }

    void SetBypass() {
        b0 = 1.0f; b1 = 0.0f; b2 = 0.0f; a1 = 0.0f; a2 = 0.0f;
    }

    void SetLowpass(float fs, float fc) {
        float w0 = 2.0f * kPi * fc / fs;
        float c = cosf(w0), s = sinf(w0);
        float alpha = s / 1.41421356f; // Butterworth Q = 1/sqrt(2)
        float a0 = 1.0f + alpha;
        b0 = ((1.0f - c) * 0.5f) / a0;
        b1 = (1.0f - c) / a0;
        b2 = b0;
        a1 = (-2.0f * c) / a0;
        a2 = (1.0f - alpha) / a0;
    }

    void SetHighpass(float fs, float fc) {
        float w0 = 2.0f * kPi * fc / fs;
        float c = cosf(w0), s = sinf(w0);
        float alpha = s / 1.41421356f; // Butterworth Q = 1/sqrt(2)
        float a0 = 1.0f + alpha;
        b0 = ((1.0f + c) * 0.5f) / a0;
        b1 = -(1.0f + c) / a0;
        b2 = b0;
        a1 = (-2.0f * c) / a0;
        a2 = (1.0f - alpha) / a0;
    }

    void SetPeaking(float fs, float fc, float q, float gainDb) {
        float A = powf(10.0f, gainDb / 40.0f);
        float w0 = 2.0f * kPi * fc / fs;
        float c = cosf(w0), s = sinf(w0);
        float alpha = s / (2.0f * q);
        float a0 = 1.0f + alpha / A;
        b0 = (1.0f + alpha * A) / a0;
        b1 = (-2.0f * c) / a0;
        b2 = (1.0f - alpha * A) / a0;
        a1 = (-2.0f * c) / a0;
        a2 = (1.0f - alpha / A) / a0;
    }

    void SetHighShelf(float fs, float fc, float q, float gainDb) {
        float A = powf(10.0f, gainDb / 40.0f);
        float w0 = 2.0f * kPi * fc / fs;
        float c = cosf(w0), s = sinf(w0);
        // CRAS/WebKit highshelf slope from Q
        float alpha = s / (2.0f * q);
        float twoSqrtAAlpha = 2.0f * sqrtf(A) * alpha;
        float a0 = (A + 1.0f) - (A - 1.0f) * c + twoSqrtAAlpha;
        b0 = (A * ((A + 1.0f) + (A - 1.0f) * c + twoSqrtAAlpha)) / a0;
        b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * c)) / a0;
        b2 = (A * ((A + 1.0f) + (A - 1.0f) * c - twoSqrtAAlpha)) / a0;
        a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * c)) / a0;
        a2 = ((A + 1.0f) - (A - 1.0f) * c - twoSqrtAAlpha) / a0;
    }

    inline float Process(float x) {
        float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        if (fabsf(z1) < 1e-20f) z1 = 0.0f;
        if (fabsf(z2) < 1e-20f) z2 = 0.0f;
        return y;
    }
};

// Linkwitz-Riley 4th-order (two cascaded Butterworth 2nd-order filters)
struct LR4Filter {
    Biquad s1, s2;
    void Reset() { s1.Reset(); s2.Reset(); }
    void SetLowpass(float fs, float fc) { s1.SetLowpass(fs, fc); s2.SetLowpass(fs, fc); }
    void SetHighpass(float fs, float fc) { s1.SetHighpass(fs, fc); s2.SetHighpass(fs, fc); }
    inline float Process(float x) { return s2.Process(s1.Process(x)); }
};

// ChromeOS CRAS / WebKit DynamicsCompressor-style band compressor
struct CrasBandCompressor {
    float threshDb = -20.0f;
    float kneeDb = 6.0f;
    float ratio = 4.0f;
    float masterGainLin = 1.0f;
    float attackCoeff = 0.0f;
    float releaseCoeff = 0.0f;
    float envDb = -96.0f;

    // Static compression curve in dB (knee starts at threshDb and ends at threshDb + kneeDb)
    float CurveOutDb(float inDb) const {
        if (inDb <= threshDb) {
            return inDb;
        }
        float over = inDb - threshDb;
        if (kneeDb > 0.01f && over < kneeDb) {
            // Smooth quadratic knee from slope 1.0 to slope 1/ratio
            float t = over / kneeDb;
            return inDb - (1.0f - 1.0f / ratio) * (0.5f * kneeDb * t * t);
        }
        // Above knee
        float kneeOut = threshDb + kneeDb - (1.0f - 1.0f / ratio) * (0.5f * kneeDb);
        return kneeOut + (over - kneeDb) / ratio;
    }

    void Configure(float fs, float thresh_db, float knee_db, float comp_ratio,
                   float attack_sec, float release_sec, float boost_db, bool autoMakeup = true) {
        threshDb = thresh_db;
        kneeDb = knee_db;
        ratio = comp_ratio;
        attackCoeff = expf(-1.0f / (fs * attack_sec));
        releaseCoeff = expf(-1.0f / (fs * release_sec));

        // Cap auto-makeup at +4 dB so quiet decaying tails (like Windows volume chime)
        // are never over-amplified while keeping full ChromeOS B&O punch on music/voice.
        float makeupDb = 0.0f;
        if (autoMakeup) {
            float fullRangeOutDb = CurveOutDb(0.0f);
            makeupDb = -fullRangeOutDb;
            if (makeupDb > 4.0f) makeupDb = 4.0f;
        }
        masterGainLin = powf(10.0f, (makeupDb + boost_db) / 20.0f);
        envDb = -96.0f;
    }

    void Reset() { envDb = -96.0f; }

    inline float ComputeGain(float l, float r) {
        float peak = fmaxf(fabsf(l), fabsf(r));
        float inDb = (peak > 1e-6f) ? (20.0f * log10f(peak)) : -120.0f;

        float coeff = (inDb > envDb) ? attackCoeff : releaseCoeff;
        envDb = coeff * envDb + (1.0f - coeff) * inDb;

        float outDb = CurveOutDb(envDb);
        float grDb = outDb - envDb; // <= 0 dB
        return masterGainLin * powf(10.0f, grDb / 20.0f);
    }
};

class ThreeBandDrc {
public:
    void Configure(float fs) {
        // 1) Exact ChromeOS jinlon/dsp.ini [drc] crossover: 400 Hz and 1000 Hz (LR4)
        for (int ch = 0; ch < 2; ch++) {
            lpLow_[ch].SetLowpass(fs, 400.0f);
            hpLow_[ch].SetHighpass(fs, 400.0f);
            lpMid_[ch].SetLowpass(fs, 1000.0f);
            hpHigh_[ch].SetHighpass(fs, 1000.0f);
        }

        // Exact ChromeOS jinlon/dsp.ini [drc] band parameters (pure CRAS boost, no auto-makeup):
        //   Band 0 (0-400 Hz):    thresh=-14, knee=3,  ratio=20, atk=0.001, rel=0.1,  boost=+2.0
        //   Band 1 (400-1000 Hz): thresh=-22, knee=30, ratio=6,  atk=0.003, rel=0.25, boost=-1.0
        //   Band 2 (1000+ Hz):    thresh=-28, knee=30, ratio=4,  atk=0.003, rel=0.25, boost=+0.5
        band_[0].Configure(fs, -14.0f,  3.0f, 20.0f, 0.001f, 0.10f,  2.0f, false);
        band_[1].Configure(fs, -22.0f, 30.0f,  6.0f, 0.003f, 0.25f, -1.0f, false);
        band_[2].Configure(fs, -28.0f, 30.0f,  4.0f, 0.003f, 0.25f,  0.5f, false);

        // 2) Exact ChromeOS jinlon/dsp.ini [eq2] (8-stage stereo B&O speaker EQ, post-DRC)
        for (int ch = 0; ch < 2; ch++) {
            eq_[ch][0].SetHighpass(fs, 150.0f);
            eq_[ch][1].SetPeaking(fs,   590.0f, 2.0f, -3.2f);
            eq_[ch][2].SetPeaking(fs,  2800.0f, 2.0f, -6.0f);
            eq_[ch][3].SetPeaking(fs,  6750.0f, 1.8f,  2.1f);
            eq_[ch][4].SetPeaking(fs, 10700.0f, 2.0f, -3.7f);
            eq_[ch][5].SetPeaking(fs,  1870.0f, 5.0f, -9.0f);
            if (ch == 0) {
                eq_[ch][6].SetHighShelf(fs, 4800.0f, 1.0f, 1.5f); // Left channel chassis compensation
            } else {
                eq_[ch][6].SetBypass();
            }
            eq_[ch][7].SetPeaking(fs,   850.0f, 3.5f, -3.8f);
        }

        // 3) Exact ChromeOS jinlon/sof-rt5682 [Speaker] db_at_100 = -450 (-4.5 dB)
        masterTrimLin_ = powf(10.0f, -4.5f / 20.0f);

        // 4) Brickwall safety limiter at -1.0 dBFS (no auto-makeup)
        limiter_.Configure(fs, -1.0f, 1.0f, 20.0f, 0.0002f, 0.04f, 0.0f, false);
        Reset();
    }

    void Reset() {
        for (int ch = 0; ch < 2; ch++) {
            lpLow_[ch].Reset();
            hpLow_[ch].Reset();
            lpMid_[ch].Reset();
            hpHigh_[ch].Reset();
            for (int s = 0; s < 8; s++) eq_[ch][s].Reset();
        }
        for (int b = 0; b < 3; b++) band_[b].Reset();
        limiter_.Reset();
    }

    void ProcessStereo(float* buf, unsigned int frames) {
        for (unsigned int i = 0; i < frames; i++) {
            float inL = buf[2 * i];
            float inR = buf[2 * i + 1];

            // Stage 1: ChromeOS [drc] (LR4 split at 400 Hz & 1000 Hz)
            float lowL = lpLow_[0].Process(inL);
            float lowR = lpLow_[1].Process(inR);
            float remL = hpLow_[0].Process(inL);
            float remR = hpLow_[1].Process(inR);
            float midL = lpMid_[0].Process(remL);
            float midR = lpMid_[1].Process(remR);
            float hiL  = hpHigh_[0].Process(remL);
            float hiR  = hpHigh_[1].Process(remR);

            float g0 = band_[0].ComputeGain(lowL, lowR);
            float g1 = band_[1].ComputeGain(midL, midR);
            float g2 = band_[2].ComputeGain(hiL, hiR);

            float outL = lowL * g0 + midL * g1 + hiL * g2;
            float outR = lowR * g0 + midR * g1 + hiR * g2;

            // Stage 2: ChromeOS [eq2] (8-stage stereo B&O EQ)
            for (int s = 0; s < 8; s++) {
                outL = eq_[0][s].Process(outL);
                outR = eq_[1][s].Process(outR);
            }

            // Stage 3: Factory -4.5 dB master trim (db_at_100 = -450) + safety limiter
            outL *= masterTrimLin_;
            outR *= masterTrimLin_;

            float gLim = limiter_.ComputeGain(outL, outR);
            outL *= gLim;
            outR *= gLim;

            if (outL > 0.98f) outL = 0.98f; else if (outL < -0.98f) outL = -0.98f;
            if (outR > 0.98f) outR = 0.98f; else if (outR < -0.98f) outR = -0.98f;

            buf[2 * i]     = outL;
            buf[2 * i + 1] = outR;
        }
    }

private:
    LR4Filter lpLow_[2], hpLow_[2], lpMid_[2], hpHigh_[2];
    CrasBandCompressor band_[3];
    Biquad eq_[2][8];
    float masterTrimLin_ = 0.59566f;
    CrasBandCompressor limiter_;
};

} // namespace jinlon
