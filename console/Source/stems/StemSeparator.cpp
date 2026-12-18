#include "StemSeparator.h"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <stdexcept>

#include "third_party/pocketfft_hdronly.h"

namespace stems
{
namespace
{
constexpr int nfft = 4096;
constexpr int hop = nfft / 4;               // 1024
constexpr int bins = nfft / 2;              // 2048 (the top bin is dropped)
constexpr int le = (segmentSamples + hop - 1) / hop;          // 336 model frames
constexpr int specPad = hop / 2 * 3;                          // 1536
constexpr int specPadRight = specPad + le * hop - segmentSamples; // 1620
constexpr int specLength = segmentSamples + specPad + specPadRight; // 347136 = le*hop + 2*specPad
constexpr int stftFrames = specLength / hop + 1;              // 340 = le + 4 (torch.stft, center=True)
constexpr int centerPad = nfft / 2;                           // 2048
constexpr int paddedLength = specLength + 2 * centerPad;      // 351232
constexpr int channels = 2;

static_assert (stftFrames == le + 4, "frame count must match the Python assertion");

// torch.hann_window(nfft) is periodic: 0.5 - 0.5 cos(2 pi n / N)
std::vector<float> hannPeriodic()
{
    std::vector<float> w (nfft);
    for (int n = 0; n < nfft; ++n)
        w[(size_t) n] = (float) (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * n / nfft));
    return w;
}

// torch / numpy 'reflect' padding (the edge sample is not repeated)
void reflectPad (const float* x, int length, int left, int right, float* out)
{
    std::copy (x, x + length, out + left);
    for (int i = 0; i < left; ++i)
        out[i] = x[left - i];
    for (int j = 0; j < right; ++j)
        out[left + length + j] = x[length - 2 - j];
}
} // namespace

const char* sourceName (int s)
{
    static const char* names[] { "drums", "bass", "other", "vocals" };
    return s >= 0 && s < numSources ? names[s] : "";
}

//==============================================================================
struct Model::Impl
{
    Ort::Env env { ORT_LOGGING_LEVEL_WARNING, "undertow-stems" };
    std::unique_ptr<Ort::Session> session;
    Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu (OrtArenaAllocator, OrtMemTypeDefault);
    Ort::RunOptions runOptions;

    std::string mixInputName, specInputName, specOutputName, timeOutputName;

    // Model buffers
    std::vector<float> mixIn;   // (1, 2, segment)
    std::vector<float> specIn;  // (1, 4, bins, le)  [L.re, L.im, R.re, R.im]
    std::vector<float> specOut; // (1, S, 4, bins, le)
    std::vector<float> timeOut; // (1, S, 2, segment)

    // DSP buffers
    const std::vector<float> window = hannPeriodic();
    std::vector<float> padded = std::vector<float> ((size_t) specLength);
    std::vector<float> centered = std::vector<float> ((size_t) paddedLength);
    std::vector<float> frame = std::vector<float> ((size_t) nfft);
    std::vector<std::complex<float>> spectrum = std::vector<std::complex<float>> ((size_t) bins + 1);
    std::vector<float> ola = std::vector<float> ((size_t) paddedLength);
    std::vector<float> envelope;

    Impl (const std::string& path, int threads)
    {
        Ort::SessionOptions opts;
        if (threads > 0)
            opts.SetIntraOpNumThreads (threads);
        opts.SetGraphOptimizationLevel (GraphOptimizationLevel::ORT_ENABLE_ALL);
        session = std::make_unique<Ort::Session> (env, path.c_str(), opts);

        Ort::AllocatorWithDefaultOptions alloc;
        if (session->GetInputCount() != 2 || session->GetOutputCount() != 2)
            throw std::runtime_error ("Not an HTDemucs model (expected 2 inputs and 2 outputs).");

        // Tell the inputs/outputs apart by rank: the time branch is rank 3/4, the spectrogram 4/5.
        for (size_t i = 0; i < 2; ++i)
        {
            const auto name = std::string (session->GetInputNameAllocated (i, alloc).get());
            const auto rank = session->GetInputTypeInfo (i).GetTensorTypeAndShapeInfo().GetShape().size();
            (rank == 3 ? mixInputName : specInputName) = name;
        }
        int sources = 0;
        for (size_t i = 0; i < 2; ++i)
        {
            const auto name = std::string (session->GetOutputNameAllocated (i, alloc).get());
            const auto shape = session->GetOutputTypeInfo (i).GetTensorTypeAndShapeInfo().GetShape();
            (shape.size() == 4 ? timeOutputName : specOutputName) = name;
            if (shape.size() >= 2)
                sources = (int) shape[1];
        }
        if (mixInputName.empty() || specInputName.empty() || timeOutputName.empty() || specOutputName.empty())
            throw std::runtime_error ("Unexpected model inputs/outputs.");
        if (sources != numSources)
            throw std::runtime_error ("Expected a 4-source model.");

        mixIn.resize ((size_t) channels * segmentSamples);
        specIn.resize ((size_t) 2 * channels * bins * le);
        specOut.resize ((size_t) numSources * 2 * channels * bins * le);
        timeOut.resize ((size_t) numSources * channels * segmentSamples);

        // torch.istft's window envelope (sum of squared windows), for all frames
        envelope.assign ((size_t) paddedLength, 0.0f);
        for (int f = 0; f < stftFrames; ++f)
            for (int n = 0; n < nfft; ++n)
                envelope[(size_t) (f * hop + n)] += window[(size_t) n] * window[(size_t) n];
    }

    // spec(): reflect-pad to specLength, torch.stft(center, reflect, normalized), drop the
    // top bin and the 2 frames at each end, store as complex-as-channels.
    void forwardSpec (const float* x, int channel)
    {
        reflectPad (x, segmentSamples, specPad, specPadRight, padded.data());
        reflectPad (padded.data(), specLength, centerPad, centerPad, centered.data());

        const float scale = 1.0f / std::sqrt ((float) nfft);
        const pocketfft::shape_t shape { (size_t) nfft };
        const pocketfft::stride_t strideIn { sizeof (float) }, strideOut { sizeof (std::complex<float>) };

        for (int f = 2; f < 2 + le; ++f)
        {
            const float* src = centered.data() + (size_t) f * hop;
            for (int n = 0; n < nfft; ++n)
                frame[(size_t) n] = src[n] * window[(size_t) n];
            pocketfft::r2c (shape, strideIn, strideOut, 0, pocketfft::FORWARD, frame.data(), spectrum.data(), scale);

            const int t = f - 2;
            float* re = specIn.data() + ((size_t) (2 * channel) * bins) * le;
            float* im = specIn.data() + ((size_t) (2 * channel + 1) * bins) * le;
            for (int k = 0; k < bins; ++k)
            {
                re[(size_t) k * le + (size_t) t] = spectrum[(size_t) k].real();
                im[(size_t) k * le + (size_t) t] = spectrum[(size_t) k].imag();
            }
        }
    }

    // ispec(): unstack complex-as-channels, pad back the top bin and 2 frames per side,
    // torch.istft(center, normalized, length = specLength), keep [specPad, specPad + segment).
    void inverseSpec (int source, int channel, float* out)
    {
        std::fill (ola.begin(), ola.end(), 0.0f);
        const float scale = std::sqrt ((float) nfft) / (float) nfft; // normalized + irfft's 1/N
        const pocketfft::shape_t shape { (size_t) nfft };
        const pocketfft::stride_t strideIn { sizeof (std::complex<float>) }, strideOut { sizeof (float) };

        const size_t base = (((size_t) source * 2 * channels) + (size_t) (2 * channel)) * bins * le;
        const float* re = specOut.data() + base;
        const float* im = re + (size_t) bins * le;

        for (int f = 2; f < 2 + le; ++f) // the padded frames are zero and add nothing
        {
            const int t = f - 2;
            for (int k = 0; k < bins; ++k)
                spectrum[(size_t) k] = { re[(size_t) k * le + (size_t) t], im[(size_t) k * le + (size_t) t] };
            spectrum[(size_t) bins] = { 0.0f, 0.0f };
            pocketfft::c2r (shape, strideIn, strideOut, 0, pocketfft::BACKWARD, spectrum.data(), frame.data(), scale);

            float* dst = ola.data() + (size_t) f * hop;
            for (int n = 0; n < nfft; ++n)
                dst[n] += frame[(size_t) n] * window[(size_t) n];
        }

        const size_t start = (size_t) centerPad + (size_t) specPad;
        for (int i = 0; i < segmentSamples; ++i)
        {
            const float env = envelope[start + (size_t) i];
            out[i] = env > 1.0e-11f ? ola[start + (size_t) i] / env : 0.0f;
        }
    }

    void run (const float* left, const float* right, float* const* out)
    {
        std::copy (left, left + segmentSamples, mixIn.data());
        std::copy (right, right + segmentSamples, mixIn.data() + segmentSamples);
        forwardSpec (left, 0);
        forwardSpec (right, 1);

        const int64_t mixShape[] { 1, channels, segmentSamples };
        const int64_t specShape[] { 1, 2 * channels, bins, le };
        const int64_t specOutShape[] { 1, numSources, 2 * channels, bins, le };
        const int64_t timeOutShape[] { 1, numSources, channels, segmentSamples };

        Ort::Value inputs[] {
            Ort::Value::CreateTensor<float> (memory, mixIn.data(), mixIn.size(), mixShape, 3),
            Ort::Value::CreateTensor<float> (memory, specIn.data(), specIn.size(), specShape, 4)
        };
        Ort::Value outputs[] {
            Ort::Value::CreateTensor<float> (memory, specOut.data(), specOut.size(), specOutShape, 5),
            Ort::Value::CreateTensor<float> (memory, timeOut.data(), timeOut.size(), timeOutShape, 4)
        };
        const char* inNames[] { mixInputName.c_str(), specInputName.c_str() };
        const char* outNames[] { specOutputName.c_str(), timeOutputName.c_str() };

        session->Run (runOptions, inNames, inputs, 2, outNames, outputs, 2);

        // Each source = frequency branch (via iSTFT) + time branch
        for (int s = 0; s < numSources; ++s)
            for (int c = 0; c < channels; ++c)
            {
                float* dst = out[s * channels + c];
                inverseSpec (s, c, dst);
                const float* t = timeOut.data() + ((size_t) s * channels + (size_t) c) * segmentSamples;
                for (int i = 0; i < segmentSamples; ++i)
                    dst[i] += t[i];
            }
    }
};

Model::Model (const std::string& path, int threads) : impl (std::make_unique<Impl> (path, threads)) {}
Model::~Model() = default;

void Model::runSegment (const float* left, const float* right, float* const* out)
{
    impl->run (left, right, out);
}

//==============================================================================
bool separate (Model& model, const float* left, const float* right, int64_t length,
               std::vector<std::vector<float>>& out, const std::function<bool (float)>& progress)
{
    out.assign ((size_t) numSources * channels, std::vector<float> ((size_t) std::max<int64_t> (length, 0), 0.0f));
    if (length <= 0)
        return true;

    // Normalise by the mono mix (as demucs' separate.py / api.py)
    double sum = 0.0;
    for (int64_t i = 0; i < length; ++i)
        sum += 0.5 * ((double) left[i] + (double) right[i]);
    const double mean = sum / (double) length;
    double var = 0.0;
    for (int64_t i = 0; i < length; ++i)
    {
        const double d = 0.5 * ((double) left[i] + (double) right[i]) - mean;
        var += d * d;
    }
    const double stdev = (length > 1 ? std::sqrt (var / (double) (length - 1)) : 0.0) + 1.0e-8;

    std::vector<float> mix[channels];
    for (int c = 0; c < channels; ++c)
    {
        const float* src = c == 0 ? left : right;
        mix[c].resize ((size_t) length);
        for (int64_t i = 0; i < length; ++i)
            mix[c][(size_t) i] = (float) (((double) src[i] - mean) / stdev);
    }

    // apply_model(split=True, overlap=0.25, transition_power=1)
    const int stride = (int) (0.75 * segmentSamples);
    std::vector<float> weight ((size_t) segmentSamples);
    const int half = segmentSamples / 2;
    for (int i = 0; i < half; ++i)
        weight[(size_t) i] = (float) (i + 1);
    for (int i = half; i < segmentSamples; ++i)
        weight[(size_t) i] = (float) (segmentSamples - i);
    const float maxWeight = *std::max_element (weight.begin(), weight.end());
    for (auto& w : weight)
        w /= maxWeight;

    std::vector<float> sumWeight ((size_t) length, 0.0f);
    std::vector<float> chunkIn[channels] { std::vector<float> ((size_t) segmentSamples), std::vector<float> ((size_t) segmentSamples) };
    std::vector<std::vector<float>> chunkOut ((size_t) numSources * channels, std::vector<float> ((size_t) segmentSamples));
    std::vector<float*> chunkOutPtrs;
    for (auto& v : chunkOut)
        chunkOutPtrs.push_back (v.data());

    const int64_t numChunks = (length + stride - 1) / stride;
    int64_t done = 0;

    for (int64_t offset = 0; offset < length; offset += stride)
    {
        const int chunkLength = (int) std::min<int64_t> (segmentSamples, length - offset);

        // TensorChunk.padded(segment): centred on the chunk, real audio around it, zeros
        // only past the ends of the track
        const int delta = segmentSamples - chunkLength;
        const int64_t start = offset - delta / 2;
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < segmentSamples; ++i)
            {
                const int64_t p = start + i;
                chunkIn[c][(size_t) i] = p >= 0 && p < length ? mix[c][(size_t) p] : 0.0f;
            }

        model.runSegment (chunkIn[0].data(), chunkIn[1].data(), chunkOutPtrs.data());

        // center_trim to the chunk, weight, accumulate
        const int trim = delta / 2;
        for (int k = 0; k < numSources * channels; ++k)
        {
            float* dst = out[(size_t) k].data() + offset;
            const float* src = chunkOut[(size_t) k].data() + trim;
            for (int i = 0; i < chunkLength; ++i)
                dst[i] += weight[(size_t) i] * src[i];
        }
        for (int i = 0; i < chunkLength; ++i)
            sumWeight[(size_t) (offset + i)] += weight[(size_t) i];

        ++done;
        if (progress && ! progress ((float) done / (float) numChunks))
            return false;
    }

    for (auto& ch : out)
        for (int64_t i = 0; i < length; ++i)
            ch[(size_t) i] = (float) ((double) ch[(size_t) i] / (double) sumWeight[(size_t) i] * stdev + mean);

    return true;
}

} // namespace stems
