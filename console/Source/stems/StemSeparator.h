#pragma once

// Music source separation (vocals / drums / bass / other) with Meta's HTDemucs v4 model,
// run through ONNX Runtime.
//
// The network itself is the ONNX export made by demucs.onnx (github.com/sevagh/demucs.onnx,
// MIT): the STFT/iSTFT are moved out of the graph. Everything around the network here
// follows the original Python (demucs/apply.py and htdemucs.py, MIT, Meta Platforms) as
// exactly as possible, so results can be checked against it sample by sample:
//   - whole-track normalisation by the mono mix's mean/std
//   - 7.8 s segments with 25% overlap and triangular cross-fades (apply_model, split=True)
//   - each segment padded with real neighbouring audio (TensorChunk.padded), not zeros
//   - torch.stft/istft semantics: periodic Hann, normalized, center + reflect padding
//   - no random time shift (apply_model shifts=0), so results are repeatable
//
// No JUCE here: the same file builds into Undertow Rack and into the command-line checker
// (tools/stemsplit.cpp) that CI runs against the official PyTorch model.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace stems
{

inline constexpr int sampleRate = 44100;
inline constexpr int segmentSamples = 343980; // int (7.8 s * 44100), the model's training length
inline constexpr int numSources = 4;

// Model output order
enum Source { drums = 0, bass = 1, other = 2, vocals = 3 };
const char* sourceName (int source); // "drums", "bass", "other", "vocals"

class Model
{
public:
    // Loads an htdemucs .onnx file. Throws std::runtime_error on failure.
    // threads = 0 lets ONNX Runtime pick.
    explicit Model (const std::string& path, int threads = 0);
    ~Model();

    // One model call on exactly segmentSamples of (already normalised) stereo audio.
    // out[source * 2 + channel] each receive segmentSamples values.
    void runSegment (const float* left, const float* right, float* const* out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

// Separates a whole stereo track at 44.1 kHz (apply_model with shifts=0, split=True,
// overlap=0.25). out is resized to numSources * 2 channels of `length` samples
// (out[source * 2 + channel]). progress(0..1) is called after each segment; return false
// from it to cancel (then separate() returns false).
bool separate (Model&, const float* left, const float* right, int64_t length,
               std::vector<std::vector<float>>& out,
               const std::function<bool (float)>& progress = {});

} // namespace stems
