// stemsplit: command-line front end for stems::separate, used by CI to check the C++
// separation against the official PyTorch demucs.
//   stemsplit model.onnx input.wav outdir [threads]
// Input: 44.1 kHz WAV (mono or stereo; 16/24/32-bit PCM or 32-bit float).
// Output: outdir/{drums,bass,other,vocals}.wav, 32-bit float stereo.

#include "../Source/stems/StemSeparator.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{
uint32_t u32 (const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24); }
uint16_t u16 (const unsigned char* p) { return (uint16_t) (p[0] | (p[1] << 8)); }

bool readWav (const std::string& path, std::vector<float>& l, std::vector<float>& r, int& rate)
{
    std::ifstream f (path, std::ios::binary);
    std::vector<unsigned char> d ((std::istreambuf_iterator<char> (f)), {});
    if (d.size() < 12 || std::memcmp (d.data(), "RIFF", 4) != 0 || std::memcmp (d.data() + 8, "WAVE", 4) != 0)
        return false;

    int fmt = 0, ch = 0, bits = 0;
    size_t pos = 12;
    while (pos + 8 <= d.size())
    {
        const uint32_t size = u32 (&d[pos + 4]);
        const unsigned char* body = &d[pos + 8];
        if (std::memcmp (&d[pos], "fmt ", 4) == 0)
        {
            fmt = u16 (body);
            ch = u16 (body + 2);
            rate = (int) u32 (body + 4);
            bits = u16 (body + 14);
            if (fmt == 0xFFFE && size >= 26)
                fmt = u16 (body + 24); // WAVE_FORMAT_EXTENSIBLE: sub-format
        }
        else if (std::memcmp (&d[pos], "data", 4) == 0)
        {
            if (ch < 1 || bits == 0)
                return false;
            const size_t bytes = bits / 8;
            const size_t frames = std::min<size_t> (size, d.size() - pos - 8) / (bytes * (size_t) ch);
            l.resize (frames);
            r.resize (frames);
            for (size_t i = 0; i < frames; ++i)
                for (int c = 0; c < std::min (ch, 2); ++c)
                {
                    const unsigned char* s = body + (i * (size_t) ch + (size_t) c) * bytes;
                    float v = 0.0f;
                    if (fmt == 3 && bits == 32)
                        std::memcpy (&v, s, 4);
                    else if (bits == 16)
                        v = (float) (int16_t) u16 (s) / 32768.0f;
                    else if (bits == 24)
                        v = (float) ((int32_t) ((s[0] << 8) | (s[1] << 16) | ((uint32_t) s[2] << 24)) >> 8) / 8388608.0f;
                    else if (bits == 32)
                        v = (float) (int32_t) u32 (s) / 2147483648.0f;
                    (c == 0 ? l : r)[i] = v;
                }
            if (ch == 1)
                r = l;
            return true;
        }
        pos += 8 + size + (size & 1);
    }
    return false;
}

void writeWav (const std::string& path, const std::vector<float>& l, const std::vector<float>& r, int rate)
{
    std::ofstream f (path, std::ios::binary);
    auto w32 = [&] (uint32_t v) { f.write (reinterpret_cast<const char*> (&v), 4); };
    auto w16 = [&] (uint16_t v) { f.write (reinterpret_cast<const char*> (&v), 2); };
    const uint32_t dataBytes = (uint32_t) (l.size() * 2 * 4);
    f.write ("RIFF", 4); w32 (36 + dataBytes); f.write ("WAVE", 4);
    f.write ("fmt ", 4); w32 (16); w16 (3); w16 (2); w32 ((uint32_t) rate); w32 ((uint32_t) rate * 8); w16 (8); w16 (32);
    f.write ("data", 4); w32 (dataBytes);
    for (size_t i = 0; i < l.size(); ++i)
    {
        f.write (reinterpret_cast<const char*> (&l[i]), 4);
        f.write (reinterpret_cast<const char*> (&r[i]), 4);
    }
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 4)
    {
        std::cerr << "usage: stemsplit model.onnx input.wav outdir [threads]\n";
        return 2;
    }

    std::vector<float> l, r;
    int rate = 0;
    if (! readWav (argv[2], l, r, rate))
    {
        std::cerr << "couldn't read " << argv[2] << "\n";
        return 1;
    }
    if (rate != stems::sampleRate)
    {
        std::cerr << "input must be 44100 Hz (got " << rate << ")\n";
        return 1;
    }

    try
    {
        const auto t0 = std::chrono::steady_clock::now();
        stems::Model model (argv[1], argc > 4 ? std::atoi (argv[4]) : 0);
        const auto t1 = std::chrono::steady_clock::now();

        std::vector<std::vector<float>> out;
        stems::separate (model, l.data(), r.data(), (int64_t) l.size(), out, [] (float p) {
            std::fprintf (stderr, "\r%5.1f%%", 100.0f * p);
            return true;
        });
        const auto t2 = std::chrono::steady_clock::now();

        const double secs = (double) l.size() / stems::sampleRate;
        const double load = std::chrono::duration<double> (t1 - t0).count();
        const double run = std::chrono::duration<double> (t2 - t1).count();
        std::fprintf (stderr, "\nmodel load %.2f s, %.1f s of audio in %.2f s (%.1fx real time)\n",
                      load, secs, run, secs / run);

        for (int s = 0; s < stems::numSources; ++s)
            writeWav (std::string (argv[3]) + "/" + stems::sourceName (s) + ".wav", out[(size_t) s * 2], out[(size_t) s * 2 + 1], rate);
    }
    catch (const std::exception& e)
    {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
