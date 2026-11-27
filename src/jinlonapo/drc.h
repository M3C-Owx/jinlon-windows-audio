/*
 * drc.h - Psychoacoustic Bass Enhancer + Warmth EQ + 3-band LR4 DRC + Limiter
 * Tuned for HP Elite c1030 Chromebook (Jinlon) MAX98357A micro-speakers.
 * Stereo-linked envelope detectors preserve stereo image width.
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
        float alpha = s / 1.41421356f;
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

struct BandCompressor {
    float threshDb = -20.0f;
    float ratio = 3.0f;
    float kneeDb = 6.0f;
    float postGainLin = 1.0f;
    float attackCoeff = 0.0f;
    float releaseCoeff = 0.0f;
    float envDb = -96.0f;

    void Configure(float fs, float thresh_db, float comp_ratio, float knee_db,
                   float attack_ms, float release_ms, float post_gain_db) {
        threshDb = thresh_db;
        ratio = comp_ratio;
        kneeDb = knee_db;
        postGainLin = powf(10.0f, post_gain_db / 20.0f);
        attackCoeff = expf(-1.0f / (fs * (attack_ms * 0.001f)));
        releaseCoeff = expf(-1.0f / (fs * (release_ms * 0.001f)));
        envDb = -96.0f;
    }

    void Reset() { envDb = -96.0f; }

    inline float ComputeGain(float l, float r) {
        float peak = fmaxf(fabsf(l), fabsf(r));
        float inDb = (peak > 1e-6f) ? (20.0f * log10f(peak)) : -120.0f;

        float coeff = (inDb > envDb) ? attackCoeff : releaseCoeff;
        envDb = coeff * envDb + (1.0f - coeff) * inDb;

        float over = envDb - threshDb;
        float halfKnee = kneeDb * 0.5f;
        float grDb = 0.0f;
        if (over <= -halfKnee) {
            grDb = 0.0f;
        } else if (over >= halfKnee) {
            grDb = over * (1.0f - 1.0f / ratio);
        } else {
            float x = over + halfKnee;
            grDb = (1.0f - 1.0f / ratio) * (x * x) / (2.0f * kneeDb);
        }

        return postGainLin * powf(10.0f, -grDb / 20.0f);
    }
};

class ThreeBandDrc {
public:
    void Configure(float fs) {
        // 1) Psychoacoustic "missing fundamental" bass harmonic generator:
        //    Extracts 45-130 Hz sub-bass (inaudible on tiny speakers) and synthesizes
        //    clean 2nd/3rd harmonics in 135-320 Hz where Jinlon speakers radiate strongly.
        subHp_.SetHighpass(fs, 45.0f);
        subLp_.SetLowpass(fs, 130.0f);
        harmHp_.SetHighpass(fs, 135.0f);
        harmLp_.SetLowpass(fs, 320.0f);

        // 2) Pre-DRC speaker voicing:
        //    +4.5 dB punch/warmth around 185 Hz (Q=0.9)
        //    -1.8 dB glare reduction around 2800 Hz (Q=1.2) so small drivers don't sound tinny
        for (int ch = 0; ch < 2; ch++) {
            warmthEq_[ch].SetPeaking(fs, 185.0f, 0.9f, 4.5f);
            glareEq_[ch].SetPeaking(fs, 2800.0f, 1.2f, -1.8f);
        }

        // 3) 3-band Linkwitz-Riley 4th-order crossover: 320 Hz and 3500 Hz
        for (int ch = 0; ch < 2; ch++) {
            lpLow_[ch].SetLowpass(fs, 320.0f);
            hpLow_[ch].SetHighpass(fs, 320.0f);
            lpMid_[ch].SetLowpass(fs, 3500.0f);
            hpHigh_[ch].SetHighpass(fs, 3500.0f);
        }

        // 4) Balanced warm 3-band DRC (trimmed -4.5 dB so 100% Windows volume is loud & clean, not harsh):
        //    Band 0 (Low < 320 Hz):     full, warm punch (+3.0 dB makeup, gentler ratio)
        //    Band 1 (Mid 320-3500 Hz):  clear vocals/body (+0.5 dB makeup)
        //    Band 2 (High > 3500 Hz):   smooth, airy treble (-0.5 dB makeup)
        band_[0].Configure(fs, -18.0f, 2.8f, 6.0f, 5.0f, 85.0f, 3.0f);
        band_[1].Configure(fs, -19.0f, 3.0f, 6.0f, 3.0f, 65.0f, 0.5f);
        band_[2].Configure(fs, -21.0f, 2.8f, 6.0f, 2.0f, 55.0f, -0.5f);

        // 5) Final brickwall safety limiter at -3.5 dBFS (protects MAX98357A at 100% volume)
        limiter_.Configure(fs, -3.5f, 20.0f, 1.0f, 0.2f, 40.0f, 0.0f);
        Reset();
    }

    void Reset() {
        subHp_.Reset();
        subLp_.Reset();
        harmHp_.Reset();
        harmLp_.Reset();
        for (int ch = 0; ch < 2; ch++) {
            warmthEq_[ch].Reset();
            glareEq_[ch].Reset();
            lpLow_[ch].Reset();
            hpLow_[ch].Reset();
            lpMid_[ch].Reset();
            hpHigh_[ch].Reset();
        }
        for (int b = 0; b < 3; b++) band_[b].Reset();
        limiter_.Reset();
    }

    void ProcessStereo(float* buf, unsigned int frames) {
        for (unsigned int i = 0; i < frames; i++) {
            float inL = buf[2 * i];
            float inR = buf[2 * i + 1];

            // Psychoacoustic sub-bass harmonic synthesis (mono-centered)
            float mono = 0.5f * (inL + inR);
            float sub = subLp_.Process(subHp_.Process(mono));
            // 2nd harmonic (abs/square) + gentle 3rd harmonic (tanh), DC stripped by harmHp_
            float rawHarm = 0.65f * fabsf(sub) + 0.35f * tanhf(sub * 2.5f);
            float harm = harmLp_.Process(harmHp_.Process(rawHarm)) * 0.40f;

            // Pre-DRC voicing + harmonic blend
            float eqL = glareEq_[0].Process(warmthEq_[0].Process(inL + harm));
            float eqR = glareEq_[1].Process(warmthEq_[1].Process(inR + harm));

            // Split into 3 bands (LR4)
            float lowL = lpLow_[0].Process(eqL);
            float lowR = lpLow_[1].Process(eqR);
            float remL = hpLow_[0].Process(eqL);
            float remR = hpLow_[1].Process(eqR);
            float midL = lpMid_[0].Process(remL);
            float midR = lpMid_[1].Process(remR);
            float hiL  = hpHigh_[0].Process(remL);
            float hiR  = hpHigh_[1].Process(remR);

            // Stereo-linked 3-band compression + makeup gain
            float g0 = band_[0].ComputeGain(lowL, lowR);
            float g1 = band_[1].ComputeGain(midL, midR);
            float g2 = band_[2].ComputeGain(hiL, hiR);

            float outL = lowL * g0 + midL * g1 + hiL * g2;
            float outR = lowR * g0 + midR * g1 + hiR * g2;

            // Final output limiter + safety ceiling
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
    Biquad subHp_, subLp_, harmHp_, harmLp_;
    Biquad warmthEq_[2], glareEq_[2];
    LR4Filter lpLow_[2], hpLow_[2], lpMid_[2], hpHigh_[2];
    BandCompressor band_[3];
    BandCompressor limiter_;
};

} // namespace jinlon
