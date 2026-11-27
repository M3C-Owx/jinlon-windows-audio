/*
 * drc.h - Exact ChromeOS Bang & Olufsen (HP Elite c1030 / Jinlon) Speaker DSP Chain
 * with live selectable profiles (B&O Stock, B&O + Bass, Movie/Voice, Flat) and trim.
 *
 * Optimized for ultra-low CPU on battery (400-800 MHz SpeedShift):
 *   - 8-sample control-rate envelope detection (8x fewer log10f/powf calls)
 *   - Zero-transcendental linear brickwall safety limiter
 *   - Bypassed biquads skipped in hot loop
 *
 * Zero heap allocations, real-time safe for audiodg.exe APOProcess.
 */
#pragma once

#include <cmath>
#include <cstring>

namespace jinlon {

static constexpr float kPi = 3.14159265358979323846f;

enum SpeakerProfile : int {
    kProfileBoStock = 0,   // Exact ChromeOS Jinlon B&O 1:1
    kProfileBoBass  = 1,   // B&O + psychoacoustic sub-bass harmonics & warmth
    kProfileVoice   = 2,   // Movie / Voice (dialogue boost + gentle DRC makeup)
    kProfileFlat    = 3,   // Bypass APO (only 150 Hz DSP HPF active)
};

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
        float alpha = s / 1.41421356f;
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

    void SetHighShelf(float fs, float fc, float q, float gainDb) {
        float A = powf(10.0f, gainDb / 40.0f);
        float w0 = 2.0f * kPi * fc / fs;
        float c = cosf(w0), s = sinf(w0);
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

struct LR4Filter {
    Biquad s1, s2;
    void Reset() { s1.Reset(); s2.Reset(); }
    void SetLowpass(float fs, float fc) { s1.SetLowpass(fs, fc); s2.SetLowpass(fs, fc); }
    void SetHighpass(float fs, float fc) { s1.SetHighpass(fs, fc); s2.SetHighpass(fs, fc); }
    inline float Process(float x) { return s2.Process(s1.Process(x)); }
};

// Control-rate (per 8 samples) ChromeOS CRAS band compressor
struct CrasBandCompressor {
    float threshDb = -20.0f;
    float kneeDb = 6.0f;
    float ratio = 4.0f;
    float masterGainLin = 1.0f;
    float attackCoeff = 0.0f;
    float releaseCoeff = 0.0f;
    float envDb = -96.0f;
    float curGain = 1.0f;

    float CurveOutDb(float inDb) const {
        if (inDb <= threshDb) return inDb;
        float over = inDb - threshDb;
        if (kneeDb > 0.01f && over < kneeDb) {
            float t = over / kneeDb;
            return inDb - (1.0f - 1.0f / ratio) * (0.5f * kneeDb * t * t);
        }
        float kneeOut = threshDb + kneeDb - (1.0f - 1.0f / ratio) * (0.5f * kneeDb);
        return kneeOut + (over - kneeDb) / ratio;
    }

    void Configure(float fs, float thresh_db, float knee_db, float comp_ratio,
                   float attack_sec, float release_sec, float boost_db,
                   float maxAutoMakeupDb = 0.0f, float blockSamples = 8.0f) {
        threshDb = thresh_db;
        kneeDb = knee_db;
        ratio = comp_ratio;
        attackCoeff = expf(-blockSamples / (fs * attack_sec));
        releaseCoeff = expf(-blockSamples / (fs * release_sec));

        float makeupDb = 0.0f;
        if (maxAutoMakeupDb > 0.0f) {
            float fullRangeOutDb = CurveOutDb(0.0f);
            makeupDb = -fullRangeOutDb;
            if (makeupDb > maxAutoMakeupDb) makeupDb = maxAutoMakeupDb;
        }
        masterGainLin = powf(10.0f, (makeupDb + boost_db) / 20.0f);
        envDb = -96.0f;
        curGain = masterGainLin;
    }

    void Reset() { envDb = -96.0f; curGain = masterGainLin; }

    inline float ComputeBlockGain(float blockPeak) {
        float inDb = (blockPeak > 1e-6f) ? (20.0f * log10f(blockPeak)) : -120.0f;
        float coeff = (inDb > envDb) ? attackCoeff : releaseCoeff;
        envDb = coeff * envDb + (1.0f - coeff) * inDb;
        float outDb = CurveOutDb(envDb);
        float grDb = outDb - envDb;
        curGain = masterGainLin * powf(10.0f, grDb / 20.0f);
        return curGain;
    }
};

// Zero-transcendental linear peak limiter (-1.0 dBFS = 0.89125)
struct FastLimiter {
    float ceiling = 0.89125f;
    float releaseCoeff = 0.99948f;
    float env = 0.0f;

    void Configure(float fs, float ceilingLin = 0.89125f, float releaseSec = 0.04f) {
        ceiling = ceilingLin;
        releaseCoeff = expf(-1.0f / (fs * releaseSec));
        env = 0.0f;
    }

    void Reset() { env = 0.0f; }

    inline float ComputeGain(float l, float r) {
        float p = fmaxf(fabsf(l), fabsf(r));
        if (p > env) {
            env = p; // instant attack
        } else {
            env *= releaseCoeff;
            if (env < 1e-12f) env = 0.0f;
        }
        return (env > ceiling) ? (ceiling / env) : 1.0f;
    }
};

class ThreeBandDrc {
public:
    void Configure(float fs, int profile = kProfileBoStock, float trimDb = 0.0f) {
        fs_ = fs;
        ApplyProfile(profile, trimDb, true);
    }

    void ApplyProfile(int profile, float trimDb, bool resetState = false) {
        if (profile < kProfileBoStock || profile > kProfileFlat) profile = kProfileBoStock;
        if (trimDb < -6.0f) trimDb = -6.0f;
        if (trimDb > 3.0f) trimDb = 3.0f;
        profile_ = profile;
        trimDb_ = trimDb;

        subHp_.SetHighpass(fs_, 45.0f);
        subLp_.SetLowpass(fs_, 130.0f);
        harmHp_.SetHighpass(fs_, 135.0f);
        harmLp_.SetLowpass(fs_, 320.0f);

        for (int ch = 0; ch < 2; ch++) {
            lpLow_[ch].SetLowpass(fs_, 400.0f);
            hpLow_[ch].SetHighpass(fs_, 400.0f);
            lpMid_[ch].SetLowpass(fs_, 1000.0f);
            hpHigh_[ch].SetHighpass(fs_, 1000.0f);
        }

        float autoMakeup = (profile_ == kProfileVoice) ? 3.5f : 0.0f;
        float b0Boost = (profile_ == kProfileBoBass) ? 3.5f : 2.0f;
        float b1Boost = (profile_ == kProfileVoice)  ? 0.5f : -1.0f;
        float b2Boost = (profile_ == kProfileVoice)  ? 1.5f : 0.5f;

        band_[0].Configure(fs_, -14.0f,  3.0f, 20.0f, 0.001f, 0.10f, b0Boost, autoMakeup, 8.0f);
        band_[1].Configure(fs_, -22.0f, 30.0f,  6.0f, 0.003f, 0.25f, b1Boost, autoMakeup, 8.0f);
        band_[2].Configure(fs_, -28.0f, 30.0f,  4.0f, 0.003f, 0.25f, b2Boost, autoMakeup, 8.0f);

        for (int ch = 0; ch < 2; ch++) {
            eq_[ch][0].SetHighpass(fs_, 150.0f);
            eq_[ch][1].SetPeaking(fs_,   590.0f, 2.0f, -3.2f);
            eq_[ch][2].SetPeaking(fs_,  2800.0f, 2.0f, -6.0f);
            eq_[ch][3].SetPeaking(fs_,  6750.0f, 1.8f,  2.1f);
            eq_[ch][4].SetPeaking(fs_, 10700.0f, 2.0f, -3.7f);
            eq_[ch][5].SetPeaking(fs_,  1870.0f, 5.0f, -9.0f);
            eq_[ch][6].SetPeaking(fs_,   850.0f, 3.5f, -3.8f);
        }
        eqLeftShelf_.SetHighShelf(fs_, 4800.0f, 1.0f, 1.5f);

        useAccent_ = false;
        if (profile_ == kProfileBoBass) {
            for (int ch = 0; ch < 2; ch++) accentEq_[ch].SetPeaking(fs_, 185.0f, 0.9f, 2.5f);
            useAccent_ = true;
        } else if (profile_ == kProfileVoice) {
            for (int ch = 0; ch < 2; ch++) accentEq_[ch].SetPeaking(fs_, 2200.0f, 1.0f, 2.5f);
            useAccent_ = true;
        }

        masterTrimLin_ = powf(10.0f, (-4.5f + trimDb_) / 20.0f);
        limiter_.Configure(fs_, 0.89125f, 0.04f);

        if (resetState) Reset();
    }

    void Reset() {
        subHp_.Reset();
        subLp_.Reset();
        harmHp_.Reset();
        harmLp_.Reset();
        eqLeftShelf_.Reset();
        for (int ch = 0; ch < 2; ch++) {
            lpLow_[ch].Reset();
            hpLow_[ch].Reset();
            lpMid_[ch].Reset();
            hpHigh_[ch].Reset();
            accentEq_[ch].Reset();
            for (int s = 0; s < 7; s++) eq_[ch][s].Reset();
        }
        for (int b = 0; b < 3; b++) band_[b].Reset();
        limiter_.Reset();
    }

    void ProcessStereo(float* buf, unsigned int frames) {
        if (profile_ == kProfileFlat) {
            float g = masterTrimLin_;
            for (unsigned int i = 0; i < frames * 2; i++) {
                float s = buf[i] * g;
                if (s > 0.98f) s = 0.98f; else if (s < -0.98f) s = -0.98f;
                buf[i] = s;
            }
            return;
        }

        const bool useBassHarm = (profile_ == kProfileBoBass);
        const bool useAcc = useAccent_;

        // Process in 8-frame control-rate blocks (8x fewer log10f/powf calls!)
        unsigned int pos = 0;
        while (pos < frames) {
            unsigned int blk = (frames - pos >= 8) ? 8 : (frames - pos);
            float lowL[8], lowR[8], midL[8], midR[8], hiL[8], hiR[8];
            float pk0 = 0.0f, pk1 = 0.0f, pk2 = 0.0f;

            for (unsigned int k = 0; k < blk; k++) {
                float inL = buf[2 * (pos + k)];
                float inR = buf[2 * (pos + k) + 1];

                if (useBassHarm) {
                    float mono = 0.5f * (inL + inR);
                    float sub = subLp_.Process(subHp_.Process(mono));
                    float rawHarm = 0.65f * fabsf(sub) + 0.35f * tanhf(sub * 2.5f);
                    float harm = harmLp_.Process(harmHp_.Process(rawHarm)) * 0.28f;
                    inL += harm;
                    inR += harm;
                }

                float lL = lpLow_[0].Process(inL);
                float lR = lpLow_[1].Process(inR);
                float rL = hpLow_[0].Process(inL);
                float rR = hpLow_[1].Process(inR);
                float mL = lpMid_[0].Process(rL);
                float mR = lpMid_[1].Process(rR);
                float hL = hpHigh_[0].Process(rL);
                float hR = hpHigh_[1].Process(rR);

                lowL[k] = lL; lowR[k] = lR;
                midL[k] = mL; midR[k] = mR;
                hiL[k]  = hL; hiR[k]  = hR;

                float p0 = fmaxf(fabsf(lL), fabsf(lR)); if (p0 > pk0) pk0 = p0;
                float p1 = fmaxf(fabsf(mL), fabsf(mR)); if (p1 > pk1) pk1 = p1;
                float p2 = fmaxf(fabsf(hL), fabsf(hR)); if (p2 > pk2) pk2 = p2;
            }

            float g0 = band_[0].ComputeBlockGain(pk0);
            float g1 = band_[1].ComputeBlockGain(pk1);
            float g2 = band_[2].ComputeBlockGain(pk2);

            for (unsigned int k = 0; k < blk; k++) {
                float outL = lowL[k] * g0 + midL[k] * g1 + hiL[k] * g2;
                float outR = lowR[k] * g0 + midR[k] * g1 + hiR[k] * g2;

                // Exact ChromeOS [eq2] (7 shared stages + left 4800 Hz shelf)
                for (int s = 0; s < 7; s++) {
                    outL = eq_[0][s].Process(outL);
                    outR = eq_[1][s].Process(outR);
                }
                outL = eqLeftShelf_.Process(outL);

                if (useAcc) {
                    outL = accentEq_[0].Process(outL);
                    outR = accentEq_[1].Process(outR);
                }

                outL *= masterTrimLin_;
                outR *= masterTrimLin_;

                float gLim = limiter_.ComputeGain(outL, outR);
                outL *= gLim;
                outR *= gLim;

                if (outL > 0.98f) outL = 0.98f; else if (outL < -0.98f) outL = -0.98f;
                if (outR > 0.98f) outR = 0.98f; else if (outR < -0.98f) outR = -0.98f;

                buf[2 * (pos + k)]     = outL;
                buf[2 * (pos + k) + 1] = outR;
            }

            pos += blk;
        }
    }

private:
    float fs_ = 48000.0f;
    int profile_ = kProfileBoStock;
    float trimDb_ = 0.0f;
    bool useAccent_ = false;
    Biquad subHp_, subLp_, harmHp_, harmLp_;
    LR4Filter lpLow_[2], hpLow_[2], lpMid_[2], hpHigh_[2];
    CrasBandCompressor band_[3];
    Biquad eq_[2][7];
    Biquad eqLeftShelf_;
    Biquad accentEq_[2];
    float masterTrimLin_ = 0.59566f;
    FastLimiter limiter_;
};

} // namespace jinlon
