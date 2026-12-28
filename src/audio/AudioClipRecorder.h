#pragma once

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

#include <juce_core/juce_core.h>

#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "audio/ApplicationAudioService.h"
#include "core/InstrumentAssignment.h"

namespace mw::clap
{
    class ClapLiveEffectSession;
}

namespace mw::audio
{
    struct AudioClipRecorderStartResult
    {
        bool success = false;
        std::string message;
        double sampleRate = 48000.0;
        int channelCount = 1;
        bool liveEffectMonitorRequested = false;
        bool liveEffectMonitorActive = false;
        std::string liveEffectMessage;
        bool recordEffectRequested = false;
        bool recordEffectActive = false;
        std::string recordEffectMessage;
    };

    struct AudioClipRecorderEffectStageOptions
    {
        mw::core::EffectSlotBackendType backendType = mw::core::EffectSlotBackendType::None;
        mw::core::VstPluginAssignment effect;
        int slotIndex = -1;
    };

    struct AudioClipRecorderLiveEffectOptions
    {
        // enabled means the selected track has one or two eligible Effect Slots available for non-destructive monitoring.
        // Saved state is restored when available; an empty state uses the plugin's default state.
        bool enabled = false;
        // monitorEnabled sends the ordered wet chain to the output while the WAV writer always keeps the normal take dry.
        bool monitorEnabled = false;
        // Record Test may request a temporary wet audition file. This is never used for project recording media.
        bool writeEffectToOutputFile = false;
        // Monitoring and temporary Record Test playback are post track/master fader; normal recorded WAVs remain dry and pre-fader.
        float monitorOutputGain = 1.0f;
        std::array<AudioClipRecorderEffectStageOptions, mw::core::maxVstEffectSlots> stages {};
        int stageCount = 0;
        std::string trackName;
        std::string unavailableMessage;
    };

    class AudioClipRecorder final : private juce::AudioIODeviceCallback
    {
    public:
        explicit AudioClipRecorder(ApplicationAudioService& audioService);
        ~AudioClipRecorder() override;

        AudioClipRecorderStartResult startRecording(const std::filesystem::path& outputWavPath,
                                                    int requestedChannels = 1,
                                                    int bitDepth = 24,
                                                    const AudioClipRecorderLiveEffectOptions& liveEffectOptions = {});
        juce::StringArray getAvailableInputDeviceNames();
        void setPreferredInputDeviceName(const juce::String& deviceName);
        juce::String getPreferredInputDeviceName() const { return preferredInputDeviceName; }
        void pause();
        void resume();
        void stop();
        bool isRecording() const { return recording.load(); }
        bool isPaused() const { return paused.load(); }
        double getSampleRate() const { return currentSampleRate; }
        long long getDroppedFrames() const { return droppedFrames.load(); }
        long long getSamplesWritten() const { return samplesWritten.load(); }
        juce::String getCurrentDeviceSummary() const;
        void setInputGainDb(double gainDb);
        bool isLiveEffectMonitorActive() const { return liveEffectMonitorActive.load(); }
        juce::String getLiveEffectMonitorSummary() const { return monitorFailed.load() ? juce::String("Monitor effects failed. Dry capture continues.") : liveEffectMonitorSummary; }
        bool isRecordEffectActive() const { return writeEffectToOutputFile.load() && effectProcessingActive.load(); }
        juce::String getRecordEffectSummary() const { return monitorFailed.load() ? juce::String("Effect chain failed. Check the dry take.") : recordEffectSummary; }

    private:
        void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
        void audioDeviceStopped() override;
        void audioDeviceIOCallback(const float* const* inputChannelData,
                                   int numInputChannels,
                                   float* const* outputChannelData,
                                   int numOutputChannels,
                                   int numSamples);
        void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                              int numInputChannels,
                                              float* const* outputChannelData,
                                              int numOutputChannels,
                                              int numSamples,
                                              const juce::AudioIODeviceCallbackContext& context);
        void processAudioBlock(const float* const* inputChannelData,
                               int numInputChannels,
                               float* const* outputChannelData,
                               int numOutputChannels,
                               int numSamples);

        void closeLiveEffectStages();
        void clearLiveEffectMonitor();

        ApplicationAudioService& audioService;
        bool sharedCallbackAttached = false;
        juce::TimeSliceThread backgroundThread { "AudioClip Recorder Writer" };
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> threadedWriter;
        std::unique_ptr<juce::AudioBuffer<float>> scratchBuffer;
        std::unique_ptr<juce::AudioBuffer<float>> effectBuffer;
        std::array<std::unique_ptr<juce::AudioPluginInstance>, mw::core::maxVstEffectSlots> liveEffectInstances;
        std::array<std::unique_ptr<mw::clap::ClapLiveEffectSession>, mw::core::maxVstEffectSlots> liveClapEffectSessions;
        std::atomic<juce::AudioFormatWriter::ThreadedWriter*> activeWriter { nullptr };
        std::atomic<bool> recording { false };
        std::atomic<bool> paused { false };
        std::atomic<bool> monitorFailed { false };
        std::atomic<long long> droppedFrames { 0 };
        std::atomic<long long> samplesWritten { 0 };
        std::atomic<float> inputGainDb { 0.0f };
        std::atomic<float> inputGainLinear { 1.0f };
        std::atomic<bool> liveEffectMonitorActive { false };
        std::atomic<bool> effectProcessingActive { false };
        std::atomic<bool> writeEffectToOutputFile { false };
        std::atomic<float> liveEffectMonitorGain { 1.0f };
        std::filesystem::path outputPath;
        juce::String preferredInputDeviceName;
        double currentSampleRate = 48000.0;
        int channelCount = 1;
        std::array<int, 2> inputChannelIndices { 0, 1 };
        int bitDepth = 24;
        int liveEffectMonitorChannels = 0;
        int effectProcessChannels = 0;
        std::array<mw::core::EffectSlotBackendType, mw::core::maxVstEffectSlots> liveEffectBackends {};
        int liveEffectStageCount = 0;
        juce::String liveEffectMonitorSummary;
        juce::String recordEffectSummary;
    };
}
