#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>
#include <atomic>
#include <memory>
#include <cstdint>
#include <functional>
#include <thread>
#include <utility>
#include <vector>
#include <deque>
#include <map>
#include <mutex>

#include "core/Project.h"
#include "core/TrackSelectionPolicy.h"
#include "audio/ApplicationAudioService.h"
#include "audio/SoundFontPresetReader.h"
#include "audio/RenderJob.h"
#include "audio/AudioClipRecorder.h"
#include "vst/VstPluginTypes.h"
#include "vst/VstLiveInstrumentSession.h"
#include "vst/VstLiveEffectSession.h"
#include "vst/VstLiveDirectPreviewEngine.h"
#include "vst/VstLiveTrackSessionManager.h"
#include "clap/ClapPluginTypes.h"
#include "clap/ClapLiveInstrumentSession.h"
#include "clap/ClapLiveEffectSession.h"
#include "clap/ClapLiveDirectPreviewEngine.h"
#include "clap/ClapLiveTrackSessionManager.h"
#include "playback/PlaybackTransportCoordinator.h"
#include "playback/MixedLiveProjectPreviewEngine.h"
#include "midi/MidiInputCoordinator.h"
#include "midi/MidiRecordingSession.h"
#include "midi/MidiLoopCaptureBridge.h"
#include "midi/MidiLoopWrapHandoff.h"
#include "midi/MidiRecordingCountIn.h"
#include "midi/MidiRecordingCountInPlayer.h"
#include "midi/MidiRecordingQuantizer.h"
#include "midi/MidiRecordingMetronome.h"
#include "midi/MidiRecordingMetronomeAudio.h"
#include "midi/MidiRecordingPunch.h"
#include "midi/MidiRecordingLoop.h"
#include "midi/MidiRecordingTakeReview.h"
#include "midi/MidiRecordingComp.h"
#include "gui/AudioClipEditorComponent.h"
#include "gui/PianoRollComponent.h"
#include "gui/MidiControllerLaneComponent.h"
#include "gui/MidiPitchBendLaneComponent.h"
#include "gui/MidiProgramChangeLaneComponent.h"
#include "gui/MidiChannelPressureLaneComponent.h"
#include "gui/MidiPolyPressureLaneComponent.h"
#include "gui/Midi14BitControllerLaneComponent.h"
#include "gui/MidiParameterLaneComponent.h"

#include "gui/HelperBubbles.h"

namespace mw::gui
{
    class SequenceConsoleComponent final : public juce::Component,
                                           public juce::SettableTooltipClient,
                                           private juce::ScrollBar::Listener
    {
    public:
        SequenceConsoleComponent()
            : verticalScrollBar(true)
        {
            setWantsKeyboardFocus(true);
            addAndMakeVisible(verticalScrollBar);
            verticalScrollBar.addListener(this);
            verticalScrollBar.setAutoHide(false);
            verticalScrollBar.setVisible(true);
        }

        ~SequenceConsoleComponent() override
        {
            verticalScrollBar.removeListener(this);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            verticalScrollBar.setBounds(area.removeFromRight(scrollBarWidth));
            updateScrollRange(false);
        }

        void setMultiLine(bool) {}
        void setReadOnly(bool) {}
        void setScrollbarsShown(bool shouldShow)
        {
            showScrollBar = shouldShow;
            verticalScrollBar.setVisible(shouldShow);
            resized();
        }

        void setColour(int colourId, juce::Colour colour)
        {
            if (colourId == juce::TextEditor::backgroundColourId)
                backgroundColour = colour;
            else if (colourId == juce::TextEditor::textColourId)
                textColour = colour;
            else if (colourId == juce::TextEditor::outlineColourId || colourId == juce::TextEditor::focusedOutlineColourId)
                outlineColour = colour;

            repaint();
        }

        void setText(const juce::String& text, juce::NotificationType = juce::sendNotification)
        {
            setTextInternal(text, true);
        }

        void setTextPreservingScroll(const juce::String& text, juce::NotificationType = juce::sendNotification)
        {
            setTextInternal(text, false);
        }

        void clear()
        {
            entries.clear();
            updateScrollRange(true);
            repaint();
        }

        void setTooltip(const juce::String&)
        {
            // Console panes intentionally do not show helper bubbles.
            juce::SettableTooltipClient::setTooltip({});
        }

        void appendMessage(const juce::String& text, juce::Colour sequenceColour, bool hasSequenceColour)
        {
            juce::StringArray lines;
            lines.addLines(text);

            if (lines.isEmpty())
                lines.add(text);

            for (const auto& line : lines)
            {
                if (line.isEmpty())
                    continue;

                entries.push_back({ line, sequenceColour, hasSequenceColour });
            }

            constexpr std::size_t maxEntries = 1200;
            if (entries.size() > maxEntries)
                entries.erase(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(entries.size() - maxEntries));

            updateScrollRange(true);
            repaint();
        }

        void setSequenceColours(const std::vector<juce::Colour>& colours)
        {
            sequenceColours = colours;
        }

        void scrollToFirstSequenceNumber(int sequenceNumber)
        {
            if (sequenceNumber <= 0)
                return;

            for (int i = 0; i < static_cast<int>(entries.size()); ++i)
            {
                if (findSequenceNumberInText(entries[static_cast<std::size_t>(i)].message) == sequenceNumber)
                {
                    scrollToEntry(i);
                    return;
                }
            }
        }

        void scrollToFirstTrackNumber(int trackNumber)
        {
            if (trackNumber <= 0)
                return;

            const juce::String selectedNeedle = ">" + juce::String(trackNumber);
            const juce::String trackNeedle = "track #" + juce::String(trackNumber);

            for (int i = 0; i < static_cast<int>(entries.size()); ++i)
            {
                const auto lower = entries[static_cast<std::size_t>(i)].message.toLowerCase();
                if (lower.contains(trackNeedle) || lower.startsWith(selectedNeedle))
                {
                    scrollToEntry(i);
                    return;
                }
            }
        }

        void setScrollStart(int pixel)
        {
            const int visibleHeight = std::max(1, getHeight());
            const int maxStart = std::max(0, getContentHeight() - visibleHeight);
            const int next = std::clamp(pixel, 0, maxStart);
            verticalScrollBar.setCurrentRangeStart(static_cast<double>(next));
            firstVisiblePixel = next;
            repaint();
        }

        juce::String getText() const
        {
            juce::String result;
            for (const auto& entry : entries)
                result << entry.message << "\n";
            return result;
        }

        void mouseDown(const juce::MouseEvent& event) override
        {
            grabKeyboardFocus();

            if (event.mods.isPopupMenu())
            {
                juce::PopupMenu menu;
                menu.addItem(1, "Copy Console Text", !getText().isEmpty());

                menu.showMenuAsync(
                    juce::PopupMenu::Options().withTargetComponent(this),
                    [this](int result)
                    {
                        if (result == 1)
                            juce::SystemClipboard::copyTextToClipboard(getText());
                    }
                );
            }
        }

        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
        {
            const int visibleHeight = std::max(1, getHeight());
            const int maxStart = std::max(0, getContentHeight() - visibleHeight);
            if (maxStart <= 0)
                return;

            const float wheelAmount = std::abs(wheel.deltaY) >= std::abs(wheel.deltaX) ? wheel.deltaY : wheel.deltaX;
            const int direction = wheelAmount < 0.0f ? 1 : -1;
            const int step = lineHeight * 3;
            setScrollStart(firstVisiblePixel + direction * step);
        }

        bool keyPressed(const juce::KeyPress& key) override
        {
            const auto mods = key.getModifiers();
            const auto ch = key.getTextCharacter();

            if ((ch == 'c' || ch == 'C') && (mods.isCommandDown() || mods.isCtrlDown()))
            {
                juce::SystemClipboard::copyTextToClipboard(getText());
                return true;
            }

            if ((ch == 'a' || ch == 'A') && (mods.isCommandDown() || mods.isCtrlDown()))
                return true;

            return false;
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(backgroundColour);

            auto area = getLocalBounds();
            if (showScrollBar)
                area.removeFromRight(scrollBarWidth);

            const auto clip = g.getClipBounds().getIntersection(area);
            const int firstLine = std::max(0, firstVisiblePixel / lineHeight);
            const int lastLine = std::min(static_cast<int>(entries.size()), 2 + (firstVisiblePixel + clip.getBottom()) / lineHeight);

            g.setFont(juce::Font(13.0f, juce::Font::plain));

            for (int i = firstLine; i < lastLine; ++i)
            {
                const auto& entry = entries[static_cast<std::size_t>(i)];
                auto row = juce::Rectangle<int>(area.getX(), i * lineHeight - firstVisiblePixel, area.getWidth(), lineHeight).reduced(6, 2);

                if (! row.intersects(clip.expanded(0, lineHeight)))
                    continue;

                if (entry.hasSequenceColour)
                {
                    const auto railColour = entry.sequenceColour.withAlpha(0.96f);
                    g.setColour(railColour);
                    g.fillRoundedRectangle(row.removeFromLeft(6).toFloat(), 2.0f);
                    row.removeFromLeft(7);

                    auto rightRail = row.removeFromRight(6);
                    g.fillRoundedRectangle(rightRail.toFloat(), 2.0f);
                    row.removeFromRight(7);
                }
                else
                {
                    row.removeFromLeft(13);
                    row.removeFromRight(13);
                }

                g.setColour(entry.message.startsWithChar('>') ? juce::Colours::white : textColour);
                g.drawFittedText(entry.message, row, juce::Justification::centredLeft, 1);
            }

            g.setColour(outlineColour);
            g.drawRect(getLocalBounds(), 1);
        }

    private:
        struct Entry
        {
            juce::String message;
            juce::Colour sequenceColour;
            bool hasSequenceColour = false;
        };

        void setTextInternal(const juce::String& text, bool scrollToEnd)
        {
            const int previousScroll = firstVisiblePixel;
            entries.clear();

            juce::StringArray lines;
            lines.addLines(text);

            for (const auto& line : lines)
            {
                if (line.isEmpty())
                    entries.push_back({ juce::String(), juce::Colours::transparentBlack, false });
                else
                    appendParsedLine(line);
            }

            updateScrollRange(scrollToEnd);
            if (!scrollToEnd)
                setScrollStart(previousScroll);
            repaint();
        }

        void scrollToEntry(int entryIndex)
        {
            const int y = std::max(0, entryIndex * lineHeight - lineHeight);
            setScrollStart(y);
        }

        static int findSequenceNumberInText(const juce::String& message)
        {
            auto findAfter = [&message](const juce::String& marker) -> int
            {
                const auto lower = message.toLowerCase();
                const auto pos = lower.indexOf(marker.toLowerCase());

                if (pos < 0)
                    return 0;

                auto tail = message.substring(pos + marker.length()).trimStart();

                if (tail.startsWithChar('#'))
                    tail = tail.substring(1).trimStart();

                return tail.getIntValue();
            };

            int number = findAfter("sequence ");
            if (number <= 0) number = findAfter("seq ");
            if (number <= 0) number = findAfter("sequence #");
            if (number <= 0) number = findAfter("seq #");
            return number;
        }

        void appendParsedLine(const juce::String& line)
        {
            const int sequenceNumber = findSequenceNumberInText(line);
            const bool hasSequenceColour = sequenceNumber > 0 && sequenceNumber <= static_cast<int>(sequenceColours.size());
            const auto colour = hasSequenceColour ? sequenceColours[static_cast<std::size_t>(sequenceNumber - 1)] : juce::Colours::transparentBlack;
            entries.push_back({ line, colour, hasSequenceColour });
        }

        int getContentHeight() const
        {
            return std::max(getHeight(), 8 + static_cast<int>(entries.size()) * lineHeight);
        }

        void updateScrollRange(bool scrollToEnd)
        {
            const int visibleHeight = std::max(1, getHeight());
            const int contentHeight = getContentHeight();

            verticalScrollBar.setRangeLimits(0.0, static_cast<double>(contentHeight));
            verticalScrollBar.setCurrentRange(
                scrollToEnd ? static_cast<double>(std::max(0, contentHeight - visibleHeight)) : static_cast<double>(std::clamp(firstVisiblePixel, 0, std::max(0, contentHeight - visibleHeight))),
                static_cast<double>(visibleHeight)
            );

            firstVisiblePixel = static_cast<int>(std::round(verticalScrollBar.getCurrentRangeStart()));
        }

        void scrollToBottom()
        {
            updateScrollRange(true);
            repaint();
        }

        void scrollBarMoved(juce::ScrollBar* scrollBarThatHasMoved, double newRangeStart) override
        {
            if (scrollBarThatHasMoved == &verticalScrollBar)
            {
                firstVisiblePixel = std::max(0, static_cast<int>(std::round(newRangeStart)));
                repaint();
            }
        }

        static constexpr int lineHeight = 20;
        static constexpr int scrollBarWidth = 16;
        std::vector<Entry> entries;
        std::vector<juce::Colour> sequenceColours;
        juce::ScrollBar verticalScrollBar;
        bool showScrollBar = true;
        int firstVisiblePixel = 0;
        juce::Colour backgroundColour { juce::Colours::black };
        juce::Colour textColour { juce::Colours::white };
        juce::Colour outlineColour { juce::Colours::grey };
    };
    struct VstHostHelperStatusSnapshot
    {
        juce::String displayName = "VST Host Helper";
        juce::String helperFolderHint = "workspace\\vst_host";
        juce::String helperExecutableName = "PoorMansStudioVstHost.exe";
        bool checked = false;
        bool executableFound = false;
        bool versionOk = false;
        bool pingOk = false;
        bool scanCommandsOk = false;
        juce::String executablePath;
        juce::String versionOutput;
        juce::String pingOutput;
        juce::String helpOutput;
        juce::String errorText;
        juce::String checkedAtLocal;

        bool allOk() const noexcept
        {
            return checked && executableFound && versionOk && pingOk && scanCommandsOk;
        }
    };

    class MainComponent final : public juce::Component,
                                public juce::MenuBarModel
    {
    public:
        explicit MainComponent(mw::audio::ApplicationAudioService& audioService);
        ~MainComponent() override;

        void paint(juce::Graphics& g) override;
        void resized() override;

        juce::StringArray getMenuBarNames() override;
        juce::PopupMenu getMenuForIndex(int topLevelMenuIndex, const juce::String& menuName) override;
        void menuItemSelected(int menuItemID, int topLevelMenuIndex) override;

        void requestCloseWithSaveAsPrompt(std::function<void()> exitCallback);

    private:
        juce::PopupMenu buildWindowMenu();
        juce::PopupMenu buildVstPluginMenu() const;
        juce::PopupMenu buildClapPluginMenu() const;
        bool hasOpenAuxiliaryWindows() const;
        bool hasOpenPluginWindows() const;
        juce::String makePluginWindowTrackMenuLabel(int trackIndex) const;
        juce::String makePluginWindowInstrumentMenuLabel(int trackIndex) const;
        juce::String makePluginWindowEffectMenuLabel(int effectWindowKey) const;

        void chooseMusicXml();
        void chooseMusicXmlAfterUnsavedCheck();
        void openProjectFile();
        void saveCurrentProjectFile(std::function<void()> afterSuccessfulSave = {});
        bool writeProjectToFile(const juce::File& file);
        void saveProjectToFileWithOverwriteWarning(juce::File file, std::function<void()> afterSuccessfulSave = {});
        void startNewProject();
        void resetProjectWorkspace();
        void setProjectDirty(bool shouldBeDirty = true);
        void clearProjectDirty();
        void finishProgrammaticProjectLoad();
        bool confirmDiscardUnsavedChanges(const juce::String& actionName, std::function<void()> proceedCallback);
        void cleanTempFolder();
        void chooseSfzFile();
        void createSfzTestMidiAndRender();
        void chooseExportFolder();
        void chooseAlbumArtImage();
        bool copyAlbumArtImageToManagedFolder(const std::filesystem::path& sourcePath);
        bool commitStagedAlbumArtToProjectFolder(const std::filesystem::path& projectFolder);
        bool isMp3OutputFormatSelected() const;
        void refreshAlbumArtControls();
        std::filesystem::path resolveAlbumArtPathForRender() const;
        void chooseSoundFont();
        void openProjectInfoWindow();
        void applyProjectInfoToGuiAndProject();

        void importMusicXmlOnly();
        void importAudioFile();
        void openAudioRecorderWindow();
        void openAudioClipEditorWindow();
        void requestCloseAudioClipEditorWindow(std::function<void()> afterClosed = {});
        void closeAudioClipEditorWindow();
        bool applyAudioClipEditorTrimMetadata(int clipId, long long requestedStartSamples, long long requestedEndSamples);
        bool resetAudioClipEditorTrimMetadata(int clipId);
        void previewAudioClipEditorClip(int clipId, long long requestedStartSamples, long long requestedEndSamples, bool playFullSource);
        void stopAudioClipEditorPreview();
        bool previewAudioClipEditorArrangement(std::vector<mw::gui::AudioClipArrangementRenderClip> arrangementClips);
        bool renderAudioClipEditorArrangementToNewTrack(std::vector<mw::gui::AudioClipArrangementRenderClip> arrangementClips);
        bool handleAudioClipEditorEnhancementRequest(mw::gui::AudioClipEnhancementRequest request);
        void closeAudioRecorderWindowWithPrompt();
        void closeAudioRecorderWindowNow();
        void startAudioRecordingTake();
        void startAudioRecorderTest();
        void finishAudioRecorderTestRecording();
        void playAudioRecorderTestAndCleanup(const std::filesystem::path& testPath);
        void stopAudioRecorderTestPlaybackAndCleanup(const std::filesystem::path& testPath = {});
        void cancelAudioRecorderTestAndCleanup();
        void stopAudioClipRecorder();
        void setAudioRecorderMicGainDb(double gainDb);
        void setAudioRecorderTrackLiveEffectEnabled(bool enabled);
        mw::audio::AudioClipRecorderLiveEffectOptions buildAudioRecorderLiveEffectOptions(int targetTrackIndex, int sourceTrackIndex);
        int getAudioRecorderTargetTrackIndex() const;
        bool trackIsBlankForAudioClipTarget(int trackIndex) const;
        bool trackHasUsableLiveEffectForAudioRecorder(int trackIndex) const;
        void pauseOrResumeAudioRecordingTake();
        void promptForPausedAudioRecordingStartOver();
        void stopAudioRecordingTake();
        void keepAudioRecordingTake();
        void redoAudioRecordingTake();
        void discardAudioRecordingTake();
        void refreshAudioRecorderInputDevices();
        void selectAudioRecorderInputDevice(const juce::String& deviceName);
        bool ensureProjectFolderReadyForAudio();
        std::filesystem::path getCurrentProjectFolder() const;
        std::filesystem::path getAudioRecordingSessionFolder();
        void clearAudioRecordingSessionStaging(bool removeFiles);
        void discardCurrentAudioClipStagingSession(const juce::String& reason);
        bool commitAppliedStagedAudioClipsToProjectFolder(const std::filesystem::path& projectFolder);
        bool exportFolderShouldResetToWorkspaceExports(const std::filesystem::path& nextProjectFolder) const;
        void syncProjectIdentityToFile(const juce::File& file);
        mw::core::AudioClipSavedFormat getSelectedAudioClipFormat() const;
        int getSelectedAudioClipQualityKbps() const;
        int createAudioClipTrackForNewClip(const juce::String& baseName);
        void addAudioClipToProject(mw::core::AudioClip clip);
        juce::String getAudioClipSummaryForTrack(int trackIndex) const;
        juce::String getAudioClipSummaryForSequence(int sequenceNumber) const;
        bool sequenceHasAudioClips(int sequenceNumber) const;
        void showAudioClipPianoRollBlockedWarning(int trackNumber, const juce::String& sourceLabel);
        void refreshAudioRecorderWindowStatus();
        mw::audio::RenderJob createRenderJobSnapshot() const;
        void renderCurrentProjectOnBackgroundThread();
        void renderSelectedTrackOnBackgroundThread();
        void renderSelectedSequenceOnBackgroundThread();
        void renderMidiCurrentProject();
        void showRenderSettingsWindow();
        void closeRenderSettingsWindow();
        void openAudioSettingsWindow();
        void closeAudioSettingsWindow();
        void openMidiInputSettingsWindow();
        void closeMidiInputSettingsWindow();
        void openPendingTakeReviewsWindow();
        void closePendingTakeReviewsWindow();
        void refreshPendingTakeReviewsUi(mw::core::StableId preferredTrackId = 0,
                                         mw::core::StableId preferredSessionId = 0);
        void refreshPendingTakeReviewIndicator();
        void resumePendingTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void archivePendingTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void snapshotActiveTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void restoreArchivedTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void requestRenameTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void renameTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId, const juce::String& newName);
        void saveTakeReviewMetadata(mw::core::StableId trackId, mw::core::StableId reviewSessionId,
                                    const juce::String& tags, const juce::String& notes);
        void requestDiscardPendingTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void discardPendingTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void duplicateArchivedTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void requestCopyArchivedTakeReviewToTrack(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void copyArchivedTakeReviewToTrack(mw::core::StableId expectedProjectId,
                                           mw::core::StableId sourceTrackId,
                                           mw::core::StableId reviewSessionId,
                                           mw::core::StableId destinationTrackId);
        void requestMoveArchivedTakeReviewToTrack(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void moveArchivedTakeReviewToTrack(mw::core::StableId expectedProjectId,
                                           mw::core::StableId sourceTrackId,
                                           mw::core::StableId reviewSessionId,
                                           mw::core::StableId destinationTrackId);
        void requestDeleteArchivedTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        void deleteArchivedTakeReview(mw::core::StableId trackId, mw::core::StableId reviewSessionId);
        bool applyMidiInputSelectionAndPersist(const mw::midi::MidiInputSelection& selection);
        bool startLiveMidiMonitoringForSelectedTrack(const mw::midi::MidiInputSelection* requestedSelection = nullptr);
        bool startLiveMidiMonitoringForTrack(int trackIndex, const mw::midi::MidiInputSelection* requestedSelection = nullptr);
        void stopLiveMidiMonitoring(bool sendPanic = true);
        void panicLiveMidiMonitoring();
        void restartLiveMidiMonitoringForSelectedTrack();
        void handleIncomingLiveMidiMessage(const juce::MidiMessage& message, double capturedProjectSeconds = -1.0);
        void receiveNativeMidiForCapture(const juce::MidiMessage& message);
        void drainCallbackMidiCapture(bool flushAtStop = false);
        // Use a dedicated updater: MenuBarModel already inherits AsyncUpdater and
        // owns its own menu-notification handler. Do not override or reuse it.
        class MidiCaptureAsyncDispatcher final : private juce::AsyncUpdater
        {
        public:
            explicit MidiCaptureAsyncDispatcher(MainComponent& owner) noexcept : owner(owner) {}
            void notify() { triggerAsyncUpdate(); }
            void cancel() { cancelPendingUpdate(); }
        private:
            void handleAsyncUpdate() override { owner.drainCallbackMidiCapture(); }
            MainComponent& owner;
        };
        void scheduleCallbackMidiCapturePump();
        void armCallbackMidiCapture();
        void disarmCallbackMidiCapture() noexcept;
        void failCallbackMidiCapture(const juce::String& reason);
        void handleMidiInputDisconnected(const juce::String& deviceName);
        bool armSelectedTrackForMidiRecording();
        void clearMidiRecordingArm();
        bool startMidiRecording();
        void stopMidiRecording(bool commitNotes = true);
        bool undoLastMidiRecordingTake();
        bool redoLastMidiRecordingTake();
        void refreshMidiRecordingUi();
        void refreshTrackAfterMidiRecordingChange(int trackIndex);
        bool beginMidiRecordingSessionForActivePlayback();
        bool startMidiRecordingProjectPlayback();
        bool startMidiRecordingCountIn();
        void completeMidiRecordingCountIn(std::uint64_t generation);
        void cancelMidiRecordingCountIn(const juce::String& reason = {});
        bool isMidiRecordingBusy() const noexcept;
        double currentMidiRecordingTransportSeconds();
        void stopMidiRecordingBackingPlayback(double preservedPositionSeconds = -1.0);
        mw::midi::MidiRecordingPunchRegion currentMidiRecordingPunchRegion() const noexcept;
        bool setMidiRecordingPunchPoint(bool setInPoint);
        void clearMidiRecordingPunchRegion();
        bool beginMidiRecordingPunchCapture(std::uint64_t generation);
        void scheduleMidiRecordingPunchBoundary(std::uint64_t generation, bool punchOutBoundary);
        void completeMidiRecordingPunchOut(std::uint64_t generation);
        bool completeMidiRecordingLoopWrap(std::uint64_t generation,
            const mw::playback::LoopWrapAcknowledgement* callbackNotice = nullptr);
        void clearMidiRecordingLoopSession(bool preserveTakeReview = false) noexcept;
        bool selectMidiRecordingLoopTakeReviewPass(int passNumber);
        void auditionMidiRecordingLoopTakeReviewPass();
        void commitMidiRecordingLoopTakeReview(bool keepAll);
        void discardMidiRecordingLoopTakeReview();
        bool restorePersistentMidiTakeReviewForSelectedTrack();
        bool restorePersistentMidiTakeReviewForTrack(int trackIndex);
        bool syncPersistentMidiTakeReviewToProject(bool markDirty);
        void clearPersistentMidiTakeReviewForTrack(int trackIndex, bool markDirty);
        bool ensureMidiRecordingLoopCompState();
        void setMidiRecordingLoopCompMode(bool enabled);
        void setMidiRecordingLoopCompGrid(int gridId);
        void selectMidiRecordingLoopCompSegment(int segmentIndex);
        void assignMidiRecordingLoopCompPass(int passNumber);
        void setMidiRecordingLoopCompBoundaryNoteMode(int modeId);
        void setMidiRecordingLoopCompCrossPassNoteMode(int modeId);
        void setMidiRecordingSustainPedalMode(int modeId);
        void addMidiRecordingLoopCompBoundary();
        void removeMidiRecordingLoopCompBoundary(std::int64_t tick);
        void auditionMidiRecordingLoopComp();
        void commitMidiRecordingLoopComp();
        void finalizeMidiRecordingAtSeconds(double stopSeconds, bool commitNotes, bool automaticPunchOut);
        int findTrackIndexByStableId(mw::core::StableId stableId) const;
        void applyAudioConfigurationAndPersist(const mw::audio::ApplicationAudioConfiguration& configuration,
                                               bool keepAudioSettingsWindowOpen = true);
        void stopRealtimeAudioForDeviceReconfiguration();
        void previewSelectedTrackOnBackgroundThread();
        void previewSelectedSequenceOnBackgroundThread();
        void previewCurrentProjectOnBackgroundThread();
        void setPianoRollPreviewNoteMapFromTracks(const std::vector<mw::core::Track>& tracks);
        void setPianoRollPreviewAudioClipMapFromClips(const std::vector<mw::core::AudioClip>& clips);
        void startRenderJobOnBackgroundThread(mw::audio::RenderJob job, const juce::String& label, bool playWhenDone = false, double previewDurationBeats = 0.0);
        void continueRenderAfterSfzWarning();
        void showSfzRenderWarning();
        void setRenderingState(bool isRendering);
        void updateRenderOutputSummary();
        void cleanupAppTempOnExit();

        void refreshSoundFontList();
        void refreshSfzList();
        std::filesystem::path getSelectedSfzPath() const;
        std::filesystem::path getSelectedSoundFontPath() const;
        mw::core::SampleBackendType getProjectDefaultBackendType() const;
        std::filesystem::path getProjectDefaultLibraryPath(mw::core::SampleBackendType backendType) const;
        std::optional<mw::vst::VstPluginDescriptor> getProjectDefaultVstPluginDescriptor();
        std::optional<mw::clap::ClapPluginDescriptor> getProjectDefaultClapPluginDescriptor();
        void applyVstPluginDescriptorToAssignment(mw::core::InstrumentAssignment& assignment, const mw::vst::VstPluginDescriptor& descriptor) const;
        void applyClapPluginDescriptorToAssignment(mw::core::InstrumentAssignment& assignment, const mw::clap::ClapPluginDescriptor& descriptor) const;
        void captureProjectDefaultVstPluginSelection();
        void captureProjectDefaultClapPluginSelection();
        void seedTrackSoundLibraryFromProjectDefaults(mw::core::Track& track);
        void seedMissingTrackSoundLibrariesFromProjectDefaults(mw::core::Project& project);
        void refreshTrackSoundLibraryDisplay();
        void applyProjectBackendSelection();
        void chooseTrackSoundLibrary();
        void assignSelectedTrackSoundLibrary(const std::filesystem::path& libraryPath, mw::core::SampleBackendType backendType);
        void showScannedVstInstrumentChooserDialog(const juce::String& title,
                                                  const juce::String& message,
                                                  std::function<void(const mw::vst::VstPluginDescriptor&)> onChoose);
        void showScannedClapInstrumentChooserDialog(const juce::String& title,
                                                   const juce::String& message,
                                                   std::function<void(const mw::clap::ClapPluginDescriptor&)> onChoose);
        void scanVstPlugins(bool showSummary);
        void openVstPluginManagerWindow();
        void openVstSettingsWindow();
        void openClapSettingsWindow();
        void scanClapPlugins(bool showSummary);
        void validateClapPluginCandidatesWithHelper();
        void openClapPluginManagerWindow();
        void refreshClapHostHelperStatusCache();
        void showClapHostHelperStatusWindow();
        void refreshVstGraphicsProfile(bool firstLaunchAutoDetect);
        juce::String runVstHostHelperCommandForStatus(const juce::File& helperFile, const juce::String& argument, int timeoutMs, int& exitCode);
        void refreshVstHostHelperStatusCache();
        void showVstHostHelperStatusWindow();
        void assignSelectedTrackVstPlugin(const mw::vst::VstPluginDescriptor& descriptor);
        void assignSelectedTrackClapPlugin(const mw::clap::ClapPluginDescriptor& descriptor);
        void applyVstPluginDescriptorToEffectSlot(mw::core::VstEffectSlotAssignment& slot, const mw::vst::VstPluginDescriptor& descriptor) const;
        void applyClapPluginDescriptorToEffectSlot(mw::core::VstEffectSlotAssignment& slot, const mw::clap::ClapPluginDescriptor& descriptor) const;
        void populateVstEffectCombo();
        void syncVstEffectControlsFromSelection();
        void applySelectedTrackVstEffectSlots();
        void recordVstEffectRenderStatusForTrack(int trackIndex, const juce::String& statusText);
        void openSelectedTrackVstPluginUi(int requestedTrackIndex = -1);
        void openSelectedTrackVstEffectUi(int effectSlotIndex = 0, int requestedTrackIndex = -1, bool applyPendingAssignment = true);
        void renderVstInstrumentTestNoteForTrack(int trackIndex, juce::String liveEditorStateOverride = {});
        void renderVstEffectTestSampleForTrack(int trackIndex, int effectSlotIndex);
        void renderClapInstrumentTestNoteForTrack(int trackIndex, juce::String liveEditorStateOverride = {});
        bool startSelectedTrackVstDirectAudition(int trackIndex, bool liveMidiInput = false);
        bool tryStartSelectedTrackVstMainTransportPreview(int trackIndex);
        void stopVstInstrumentLiveAudition(bool deleteTempFile = true);
        void beginVstDirectPreviewCompletionPolling();
        void cancelVstDirectPreviewCompletionPolling();
        void scheduleVstDirectPreviewCompletionPoll(int generation);
        void handleVstDirectPreviewCompletionPoll(int generation);
        void armSelectedTrackClapLiveEngineSession();
        void disarmClapLiveEngineSession(bool logIfInactive = true);
        bool startSelectedTrackClapDirectAudition(int trackIndex, bool liveMidiInput = false);
        bool tryStartSelectedTrackClapMainTransportPreview(int trackIndex);
        bool tryStartMixedLiveProjectPreview();
        bool startPreparedMixedLiveProjectPreview(const std::vector<int>& liveClapTrackIndices,
                                                  const std::vector<int>& liveVstTrackIndices,
                                                  std::vector<mw::clap::ClapLiveDirectPreviewAudioSourceRequest> audioSources,
                                                  std::uint64_t transportGeneration,
                                                  bool hybridMode);
        std::optional<mw::clap::ClapLiveDirectPreviewAudioSourceRequest> loadClapPreviewAudioSource(
            const std::filesystem::path& wavPath,
            const juce::String& displayName,
            double sourceStartSeconds) const;
        void startRenderedFallbackForMixedLivePreview(std::vector<int> liveClapTrackIndices,
                                                        std::vector<int> liveVstTrackIndices,
                                                        mw::audio::RenderJob fallbackJob,
                                                        std::uint64_t transportGeneration,
                                                        mw::core::StableId projectId);
        void closeMixedLiveProjectPreviewTrackSessions();
        void stopLivePlaybackBeforeProjectMutation();
        void stopClapInstrumentLiveAudition(bool deleteTempFile = true);
        void beginClapDirectPreviewCompletionPolling();
        void cancelClapDirectPreviewCompletionPolling();
        void scheduleClapDirectPreviewCompletionPoll(int generation);
        void handleClapDirectPreviewCompletionPoll(int generation);
        juce::String captureOpenVstPluginStateForTrack(int trackIndex, bool updateTrackAssignment, bool logCapture);
        juce::String captureOpenVstEffectStateForTrack(int trackIndex, int effectSlotIndex, bool updateTrackAssignment, bool logCapture);
        int captureOpenVstPluginStatesForPreview(const juce::String& contextLabel);
        int captureOpenVstPluginStatesForProjectSave();
        bool closeVstPluginWindowForTrack(int trackIndex, const juce::String& reason = {});
        void closeAllVstPluginWindows();
        int closePluginEditorWindowGroups(bool includeVst, bool includeClap);
        void closeAllPluginWindows();
        void closeAllOpenWindows();
        void finishClosingAllOpenWindows();

        void populateInstrumentCombo();
        void refreshPresetListFromSelectedSoundFont();
        bool enforceProjectTrackLimit(mw::core::Project& project, const juce::String& sourceLabel);
        bool canAddAnotherTrack(const juce::String& actionLabel);
        mw::core::TrackSelectionSnapshot captureCurrentTrackSelection() const;
        void refreshTrackSelector();
        void refreshTrackSelector(const mw::core::TrackSelectionSnapshot& selection);
        void openTrackManagerWindow();
        bool trackPassesManagerFilter(int trackIndex) const;
        void refreshTrackManagerText(bool jumpToActiveSequence = true);
        void syncTrackManagerSelectionFromCurrentTrack(bool refreshConsole, bool jumpToTrack);
        void refreshSequenceMembershipDisplays(int sourceSequenceNumber = 0, int targetSequenceNumber = 0, bool scrollToSourceSequence = false);
        juce::String formatSequenceTrackSummary(int sequenceIndex) const;
        void selectTrackFromManagerPage();
        void selectSequenceFromManagerPage();
        void selectSequenceFromMap(int sequenceIndex, bool focusFirstTrack);
        void openSelectedTrackInPianoRollFromManager();
        void openSelectedTrackInAudioClipEditorFromManager();
        void importFilesAsSequence();
        std::optional<mw::core::Project> importProjectFromPath(const std::filesystem::path& path);
        std::int64_t getProjectEndTick() const;
        std::int64_t getSequenceEndTickIncludingAudioClips(int sequenceNumber, std::int64_t fallbackEndTick) const;
        void expandSequenceEndTickForAudioClip(const mw::core::AudioClip& clip);
        void refreshAfterMultiFileImport();
        void rebuildSectionsFromTracksIfNeeded();
        void recordImportSection(const juce::String& name, const std::filesystem::path& sourcePath, std::int64_t startTick, std::int64_t endTick, const std::vector<int>& trackNumbers, bool isLayer, const juce::String& createdBy = "manual");
        int allocateNextSequenceId() const;
        int allocateNextDefaultSequenceNumber() const;
        int sequenceDefaultNumberFromName(const juce::String& name) const;
        juce::String makeDefaultSequenceName(const std::filesystem::path& sourcePath, const juce::String& fallbackName) const;
        bool isPianoRollOpenForSequence(int sequenceIndex) const;
        void focusFirstSequenceAfterSequenceRemoval();
        void syncSequencesToProjectMetadata();
        void normalizeEmptySequencesAfterMembershipChange();
        void restoreSequencesFromProjectMetadata();
        void appendImportedProjectAsNewTracksInSequence(mw::core::Project importedProject, const std::filesystem::path& sourcePath, int targetSequenceIndex, std::int64_t startTick);
        juce::Colour getSequenceColourForIndex(int sequenceIndex) const;
        void applySectionStartBeatFromManager();
        void nudgeSequenceStartFromManager(double beatDelta);
        std::optional<std::pair<int, juce::String>> createBlankSequenceOnly(const juce::String& actionLabel, bool focusNewSequence);
        void removeSelectedSequenceFromManager();
        void captureTrackManagerUndoState(const juce::String& actionLabel);
        void undoTrackManagerEdit();
        void redoTrackManagerEdit();
        void linkTrackToSectionFromManager();
        void unlinkTrackFromSectionFromManager();
        void moveTrackToSequenceFromManager();
        bool applyTrackSequenceChangeFromManager(int targetSequenceNumber, bool createIfNeeded, int trackNumberOverride = 0);
        void openSequenceColorEditorFromManager();
        bool applySequenceColorFromEditor(juce::Colour selectedColour);
        void renameSequenceFromManager();
        void editSequenceNotesFromManager();
        void toggleSequenceLockFromManager();
        int getSequenceIndexForTrack(int trackNumber) const;
        void updateActiveSequenceFromSelectedTrack();
        void applyTrackStartBeatFromManager();
        void duplicateTrackToStartBeatFromManager();
        int getSelectedTrackIndex() const;
        void syncTrackInspectorFromSelection();
        void applyTrackInspector();
        void addManualTrack();
        void duplicateSelectedTrack();
        void removeSelectedTrack();
        void renameSelectedTrack(std::function<void()> onApplied = {});
        void refreshNoteEditor();
        void applyProjectTimingSettings();
        void applyNoteEditorToTrack();
        void addNoteToSelectedTrack();
        void removeLastNoteFromSelectedTrack();
        void openRawNotesWindow();
        void openPianoRollWindow();
        void openMidiControllerLaneWindow();
        void closeMidiControllerLaneWindow();
        void openMidiPitchBendLaneWindow();
        void closeMidiPitchBendLaneWindow();
        void openMidiProgramChangeLaneWindow();
        void closeMidiProgramChangeLaneWindow();
        void openMidiChannelPressureLaneWindow();
        void closeMidiChannelPressureLaneWindow();
        void openMidiPolyPressureLaneWindow();
        void closeMidiPolyPressureLaneWindow();
        void openMidi14BitControllerLaneWindow();
        void closeMidi14BitControllerLaneWindow();
        void openMidiParameterLaneWindow();
        void closeMidiParameterLaneWindow();
        mw::core::StableId getSelectedTrackStableId() const;
        std::int64_t getControllerLanePreviewTick() const;
        juce::String getSelectedTrackDisplayName() const;
        juce::String getTrackDisplayName(int trackIndex) const;
        void applyPianoRollSettings();
        void updateBeatWindowButtonHighlights(int beatWindow);
        void fitPianoRollToSelectedTrack();
        int getSelectedTrackEndBeat() const;
        int getTrackEndBeat(int trackIndex) const;
        int getCurrentPianoRollBeatWindow() const;
        int getCurrentPianoRollStartBeat() const;
        int getCurrentPianoRollTotalPages() const;
        void updatePianoRollPageIndicator();
        void previousPianoRollWindow();
        void nextPianoRollWindow();
        void jumpToPianoRollWindow();
        void jumpToPianoRollKey();
        void updatePianoRollKeyRangeLabel();
        void renderPianoRollPreview();
        void openPianoRollPreviewPlayerWindow();
        void playPianoRollPreview();
        void playPianoRollPreviewFile(const std::filesystem::path& previewPath);
        bool seekPianoRollPreviewToSeconds(double seconds);
        double getPianoRollPreviewCurrentSeconds() const;
        double getPianoRollPreviewTotalSeconds() const;
        void pausePianoRollPreview();
        void stopPianoRollPreview();
        void playProjectPreview();
        void stopProjectPreview();
        std::filesystem::path findLatestProjectPreviewFile() const;
        void cleanupPianoRollPreviewFiles();
        void cleanupGeneratedPreviewFiles();
        void syncPianoRollFromSelectedTrack();
        void updateVolumeLabels();
        void captureProjectUserSettings();
        void applyProjectUserSettingsToGui();
        void applyThemePreset(int presetId);
        void saveThemePreference();
        void loadThemePresets();

        juce::Colour getConsoleColourForMessage(const juce::String& message) const;
        void logMessage(const juce::String& message);
        void updateTrackSummary(const mw::core::Project& project);
        void updateRenderTargetLabel();
        void refreshMainSequenceSelector();
        void refreshActiveSequenceThoughtsEditor();
        void syncSequenceThoughtsFromEditor();
        void showSequenceListPickerWindow(const juce::String& title, const juce::String& instructions, int initialSequenceNumber, std::function<void(int)> applyExistingCallback, std::function<std::optional<std::pair<int, juce::String>>()> createNewCallback);
        void closeSequenceListPickerWindow();
        void showChangeActiveSequenceDialog();
        bool applyActiveSequenceNumberFromMain(int targetSequenceNumber, bool createIfNeeded);
        void setDefaultPaths();
        void saveUserSettingsNow();
        void configureHelperBubbles();
        void setHelperBubblesEnabled(bool enabled);
        void setPluginCompatibilityWarningsEnabled(bool enabled);
        bool pluginCompatibilityWarningsEnabled() const;
        void showPluginExperimentalWarningIfNeeded(bool warningsEnabled);
        void showVstExperimentalWarningIfNeeded();
        void showClapExperimentalWarningIfNeeded();
        bool selectedTrackHasAppliedVstPlugin() const;
        bool selectedTrackHasOpenableVstEffect(int effectSlotIndex) const;
        void updateOpenVstPluginButtonState();
        bool ensureSelectedTrackHasSequenceForPianoRoll();

        void startTrackManagerEditSession();
        void refreshTrackManagerSessionSnapshotIfClean();
        void markTrackManagerEditorDirty(const juce::String& actionLabel = {});
        void clearTrackManagerEditorDirty();
        void updateTrackManagerWindowDirtyIndicator();
        void applyTrackManagerEditorChanges();
        void discardTrackManagerEditorChanges();
        void closeTrackManagerWindowWithDirtyCheck();
        void finishClosingTrackManagerWindow();
        void recordExternalTrackStateUpdate(int trackIndex, bool marksProjectDirty = true);
        void preserveExternalTrackStateUpdates(mw::core::Project& restoredProject) const;

        void populateNoteEditorFromNotes(const std::vector<mw::core::NoteEvent>& notes);
        struct PianoRollEditorWindowState;
        void markPianoRollEditorDirty();
        void markPianoRollEditorDirty(PianoRollEditorWindowState& state);
        void clearPianoRollEditorDirty();
        void clearPianoRollEditorDirty(PianoRollEditorWindowState& state);
        void refreshAggregatePianoRollDirtyFlag();
        void updatePianoRollWindowDirtyIndicator();
        void updatePianoRollWindowDirtyIndicator(PianoRollEditorWindowState& state);
        bool applyPianoRollEditorChanges();
        bool applyPianoRollEditorChanges(PianoRollEditorWindowState& state);
        void discardPianoRollEditorChanges();
        void discardPianoRollEditorChanges(PianoRollEditorWindowState& state);
        void closePianoRollWindowWithDirtyCheck();
        void closePianoRollWindowWithDirtyCheck(int trackIndex);
        void finishClosingPianoRollWindow();
        void finishClosingPianoRollWindow(int trackIndex);
        PianoRollEditorWindowState* findPianoRollEditorWindow(int trackIndex) const;
        void applyPianoRollSettings(PianoRollEditorWindowState& state, bool commitTrackSettings = true);
        void fitPianoRollToTrack(PianoRollEditorWindowState& state);
        void refreshPianoRollTrackSoundLibraryDisplay(PianoRollEditorWindowState& state);
        juce::String resolvePianoRollInstrumentName(const PianoRollEditorWindowState& state, const mw::core::InstrumentAssignment& assignment) const;
        juce::String getPianoRollHeaderInstrumentTextForState(const PianoRollEditorWindowState& state) const;
        void populatePianoRollInstrumentCombo(PianoRollEditorWindowState& state);
        void choosePianoRollTrackSoundLibrary(PianoRollEditorWindowState& state);
        void assignPianoRollTrackSoundLibrary(PianoRollEditorWindowState& state, const std::filesystem::path& libraryPath, mw::core::SampleBackendType backendType);
        void applyPianoRollInstrumentSelection(PianoRollEditorWindowState& state, bool captureUndo = true);
        bool applyPendingPianoRollTrackSettings(PianoRollEditorWindowState& state);
        void discardPendingPianoRollTrackSettings(PianoRollEditorWindowState& state);
        void capturePianoRollInstrumentUndoState(PianoRollEditorWindowState& state, const juce::String& actionLabel);
        bool undoPianoRollEditorAction(PianoRollEditorWindowState& state);
        bool redoPianoRollEditorAction(PianoRollEditorWindowState& state);
        void refreshOpenPianoRollInstrumentControls();
        int getPianoRollBeatWindow(const PianoRollEditorWindowState& state) const;
        int getPianoRollStartBeat(const PianoRollEditorWindowState& state) const;
        int getPianoRollTotalPages(const PianoRollEditorWindowState& state) const;
        void updatePianoRollPageIndicator(PianoRollEditorWindowState& state);
        void updatePianoRollKeyRangeLabel(PianoRollEditorWindowState& state);
        void updateBeatWindowButtonHighlights(PianoRollEditorWindowState& state, int beatWindow);
        void focusOpenWindowByMenuId(int menuItemID);
        int getFirstOpenPianoRollTrackNumberForSequence(int sequenceIndex) const;
        void updateOpenPianoRollTrackNames();
        void refreshOpenPianoRollAfterTrackSequenceMove(int trackIndex);
        std::int64_t getSequenceStartTickForTrackIndex(int trackIndex) const;
        std::vector<mw::core::NoteEvent> makeSequenceLocalNotesForTrack(int trackIndex) const;
        std::vector<mw::core::NoteEvent> makeAbsoluteNotesForTrackFromLocal(int trackIndex, const std::vector<mw::core::NoteEvent>& localNotes) const;
        int getTrackLocalEndBeat(int trackIndex) const;
        void expandSequenceEndTickForTrack(int trackIndex);
        void refreshOpenPianoRollAfterSequenceTimingChange(int sequenceNumber);
        void applySequenceContainerTimingToProjectSnapshot(mw::core::Project& project) const;

        juce::TextButton chooseMusicXmlButton {"Start From File"};
        juce::TextButton importAudioButton {"Import Audio"};
        juce::TextButton recordAudioButton {"Record Audio"};
        juce::TextButton newProjectButton {"New Project"};
        juce::TextButton openProjectButton {"Open .mwproj"};
        juce::TextButton saveProjectButton {"Save Project"};
        juce::TextButton cleanTempButton {"Clean Temp"};
        juce::TextButton saveSettingsButton {"Save Settings"};
        juce::TextButton editInfoButton {"Edit Info"};
        juce::ToggleButton attachAlbumArtToggle {"Attach Album Art"};
        juce::TextButton exportFolderButton {"Choose Export Folder"};
        juce::TextButton browseSoundFontButton {"C"};
        juce::TextButton refreshSoundFontsButton {"Refresh"};
                juce::TextButton sfzButton {"C"};
        juce::TextButton refreshSfzButton {"Refresh"};
        juce::TextButton sfzTestButton {"Test SFZ"};
        juce::TextButton applyBackendButton {"Apply Project Defaults"};
        juce::TextButton applyTrackButton {"Apply Track Settings"};
        juce::TextButton changeTrackLibraryButton {"Change Library"};
        juce::TextButton openVstPluginButton {"Open Plugin Instrument"};
        juce::TextButton openVstEffectButton {"Open Slot 1"};
        juce::TextButton openVstEffect2Button {"Open Slot 2"};
        juce::TextButton trackSfzButton {"Track SFZ"};
        juce::TextButton addTrackButton {"Add Blank"};
        juce::TextButton duplicateTrackButton {"Duplicate"};
        juce::TextButton removeTrackButton {"Remove"};
        juce::TextButton renameTrackButton {"Rename"};
        juce::TextButton trackManagerButton {"Track Manager"};
        juce::TextButton applyTimingButton {"Apply Timing"};
        juce::TextButton applyNotesButton {"Update Notes"};
        juce::TextButton showRawNotesButton {"Show Raw Notes"};
        juce::TextButton addNoteButton {"Add Note"};
        juce::TextButton removeNoteButton {"Remove Last Note"};
        juce::TextButton deletePianoRollNoteButton {"Delete Selected"};
        juce::TextButton syncPianoRollButton {"Sync Roll"};
        juce::TextButton openPianoRollButton {"Open Piano Roll"};
        juce::TextButton midiControllerLaneButton {"Controller Lane"};
        juce::TextButton audioClipEditorButton {"AudioClip Editor"};
        juce::TextButton setBeatWindow4Button {"4"};
        juce::TextButton setBeatWindow8Button {"8"};
        juce::TextButton setBeatWindow16Button {"16"};
        juce::TextButton setBeatWindow32Button {"32"};
        juce::TextButton setBeatWindow64Button {"64"};
        juce::TextButton previousPianoRollWindowButton {"Prev Window"};
        juce::TextButton nextPianoRollWindowButton {"Next Window"};
        juce::TextButton jumpPianoRollPageButton {"Go"};
        juce::TextButton jumpPianoRollKeyButton {"Go Key"};
        juce::TextButton pianoRollNotesDownButton {"Notes Down"};
        juce::TextButton pianoRollNotesUpButton {"Notes Up"};
        juce::TextButton copyPianoRollNoteButton {"Copy"};
        juce::TextButton pastePianoRollNoteButton {"Paste"};
        juce::TextButton undoPianoRollButton {"Undo"};
        juce::TextButton redoPianoRollButton {"Redo"};
        juce::TextButton clearPianoRollSelectionButton {"Clear Sel"};
        juce::TextButton openPianoRollPreviewPlayerButton {"Player"};
        juce::TextButton playProjectPreviewButton {"Play Preview"};
        juce::TextButton stopProjectPreviewButton {"Stop"};
        juce::TextButton renderButton {"Render Project"};
        juce::TextButton renderSettingsButton {"Render Settings"};
        juce::TextButton renderSelectedTrackButton {"Render Track"};
        juce::TextButton renderSelectedSequenceButton {"Render Seq"};
        juce::TextButton renderMidiButton {"Render MIDI"};
        juce::TextButton cancelRenderButton {"Cancel Render"};
        juce::TextButton previewButton {"Preview WAV"};

        juce::MenuBarComponent menuBar { this };

        juce::Label titleLabel;
        juce::Label renderStatusLabel;
        juce::Label renderTargetLabel;
        juce::TextButton pendingTakeReviewsButton { "Pending Takes: 0" };
        juce::Label sequenceSelectorLabel;
        juce::TextEditor sequenceSelectorBox;
        juce::TextButton changeActiveSequenceButton { "Chg Seq" };
        juce::Label sequenceThoughtsLabel;
        juce::TextEditor sequenceThoughtsBox;
        juce::Label themeLabel;
        juce::Label musicXmlLabel;
        juce::Label exportFolderLabel;
        juce::Label projectDefaultsLabel;
        juce::Label soundFontLabel;
        juce::Label fluidSynthLabel;
        juce::Label ffmpegLabel;
        juce::Label backendLabel;
        juce::Label sfzLabel;
        juce::Label sfizzLabel;
        juce::Label sfzKeySwitchLabel;
        juce::Label sfzCc1Label;
        juce::Label sfzCc11Label;
        juce::Label baseNameLabel;
        juce::Label outputFormatLabel;
        juce::Label audioClipFormatLabel;
        juce::Label audioClipQualityLabel;
        juce::Label sampleRateLabel;
        juce::Label bitrateLabel;
        juce::Label channelsLabel;
        juce::Label renderWorkersLabel;
        juce::Label renderOutputSummaryLabel;
        juce::Label albumArtStatusLabel;
        juce::Label trackLabel;
        juce::Label trackSoundLibraryLabel;
        juce::Label instrumentLabel;
        juce::Label vstEffectLabel;
        juce::Label vstEffect2Label;
        juce::Label vstEffectStatusLabel;
        juce::Label trackVolumeLabel;
        juce::Label masterVolumeLabel;
        juce::Label tempoLabel;
        juce::Label timeSignatureLabel;
        juce::Label loopCountLabel;
        juce::Label noteEditorLabel;
        juce::Label pianoRollHelpLabel;
        juce::Label pianoRollBpmLabel;
        juce::Label pianoRollTimeSigLabel;
        juce::Label pianoRollBeatWindowLabel;
        juce::Label pianoRollStartBeatLabel;
        juce::Label pianoRollNoteLengthLabel;
        juce::Label pianoRollVelocityLabel;
        juce::Label pianoRollSnapLabel;
        juce::Label pianoRollPageLabel;
        juce::Label pianoRollPageInputLabel;
        juce::Label pianoRollKeyRangeLabel;
        juce::Label pianoRollKeyJumpLabel;

        juce::TextEditor musicXmlPathBox;
        juce::TextEditor exportFolderBox;
        juce::TextEditor soundFontPathBox;
        juce::TextEditor fluidSynthPathBox;
        juce::TextEditor ffmpegPathBox;
        juce::TextEditor sfzPathBox;
        juce::TextEditor sfizzPathBox;
        juce::TextEditor sfzKeySwitchBox;
        juce::TextEditor sfzCc1Box;
        juce::TextEditor sfzCc11Box;
        juce::TextEditor baseNameBox;
        juce::TextEditor metadataTitleBox;
        juce::TextEditor metadataArtistBox;
        juce::TextEditor metadataAlbumArtistBox;
        juce::TextEditor metadataAlbumBox;
        juce::TextEditor metadataGenreBox;
        juce::TextEditor metadataTrackNumberBox;
        juce::TextEditor metadataYearBox;
        juce::TextEditor tempoBox;
        juce::TextEditor timeSignatureBox;
        juce::TextEditor loopCountBox;
        juce::TextEditor pianoRollBpmBox;
        juce::TextEditor pianoRollTimeSigBox;
        juce::TextEditor pianoRollBeatWindowBox;
        juce::TextEditor pianoRollStartBeatBox;
        juce::TextEditor pianoRollNoteLengthBox;
        juce::TextEditor pianoRollVelocityBox;
        juce::TextEditor pianoRollPageBox;
        juce::TextEditor pianoRollKeyJumpBox;
        juce::TextEditor trackSoundLibraryBox;

        juce::ComboBox soundFontCombo;
        juce::ComboBox backendCombo;
        juce::ComboBox sfzCombo;
        juce::ComboBox outputFormatCombo;
        juce::ComboBox audioClipFormatCombo;
        juce::ComboBox audioClipQualityCombo;
        juce::ComboBox sampleRateCombo;
        juce::ComboBox bitrateCombo;
        juce::ComboBox channelsCombo;
        juce::ComboBox renderWorkersCombo;
        juce::ComboBox themeCombo;
        juce::ComboBox trackCombo;
        juce::ComboBox instrumentCombo;
        juce::ComboBox vstEffectCombo;
        juce::ComboBox vstEffect2Combo;
        juce::ComboBox trackBackendCombo;
        juce::TextEditor pianoRollSnapBox;
        juce::ComboBox pianoRollBeatWindowCombo;

        juce::ToggleButton muteToggle {"Mute"};
        juce::ToggleButton soloToggle {"Solo"};
        juce::ToggleButton enableVstEffectsToggle {"Enable"};
        juce::ToggleButton bypassVstEffectToggle {"Bypass"};
        juce::ToggleButton enableVstEffect2Toggle {"Enable"};
        juce::ToggleButton bypassVstEffect2Toggle {"Bypass"};

        juce::Slider trackVolumeSlider;
        juce::Slider masterVolumeSlider;

        juce::TextEditor trackSummaryBox;
        SequenceConsoleComponent trackManagerBox;
        juce::TextEditor trackManagerSelectBox;
        juce::TextEditor trackManagerStartBeatBox;
        juce::TextEditor trackManagerSectionBox;
        juce::TextEditor trackManagerSectionStartBeatBox;
        juce::TextEditor trackManagerMapStartBeatBox;
        juce::TextEditor trackManagerMapBeatWindowBox;
        SequenceConsoleComponent logBox;
        juce::TextEditor noteEditorBox;

        std::map<int, juce::String> lastVstEffectRenderStatusByTrack;

        struct PianoRollEditorWindowState
        {
            int trackIndex = -1;
            bool dirty = false;
            bool suppressDirty = false;

            PianoRollComponent roll;
            juce::TextEditor bpmBox;
            juce::TextEditor timeSigBox;
            juce::TextEditor beatWindowBox;
            juce::TextEditor startBeatBox;
            juce::TextEditor noteLengthBox;
            juce::TextEditor velocityBox;
            juce::TextEditor snapBox;
            juce::TextEditor pageBox;
            juce::TextEditor keyJumpBox;
            juce::TextEditor trackSoundLibraryBox;
            juce::ComboBox trackBackendCombo;
            juce::ComboBox instrumentCombo;

            juce::Label pageLabel;
            juce::Label keyRangeLabel;
            juce::Label keyJumpLabel;

            juce::TextButton keyJumpButton {"Go Key"};
            juce::TextButton notesDownButton {"Notes Down"};
            juce::TextButton notesUpButton {"Notes Up"};
            juce::TextButton beat4Button {"4"};
            juce::TextButton beat8Button {"8"};
            juce::TextButton beat16Button {"16"};
            juce::TextButton beat32Button {"32"};
            juce::TextButton beat64Button {"64"};
            juce::TextButton previousButton {"Prev Window"};
            juce::TextButton nextButton {"Next Window"};
            juce::TextButton jumpPageButton {"Go"};
            juce::TextButton copyButton {"Copy"};
            juce::TextButton pasteButton {"Paste"};
            juce::TextButton undoButton {"Undo"};
            juce::TextButton redoButton {"Redo"};
            juce::TextButton clearSelectionButton {"Clear Sel"};
            juce::TextButton changeLibraryButton {"Change Library"};

            std::vector<mw::audio::SoundFontPreset> instrumentPresets;
            mw::core::InstrumentAssignment pendingInstrumentAssignment;
            bool hasPendingInstrumentAssignment = false;
            std::vector<mw::core::InstrumentAssignment> instrumentUndoStack;
            std::vector<mw::core::InstrumentAssignment> instrumentRedoStack;
            bool suppressInstrumentChange = false;

            std::unique_ptr<juce::Component> content;
            std::unique_ptr<juce::DocumentWindow> window;
        };

        mw::audio::ApplicationAudioService& applicationAudioService;
        PianoRollComponent pianoRoll;
        std::map<int, std::unique_ptr<PianoRollEditorWindowState>> pianoRollEditorWindows;
        std::unique_ptr<juce::DocumentWindow> pianoRollWindow;
        std::unique_ptr<juce::DocumentWindow> pianoRollPreviewPlayerWindow;
        std::unique_ptr<juce::DocumentWindow> midiControllerLaneWindow;
        std::unique_ptr<juce::DocumentWindow> midiPitchBendLaneWindow;
        std::unique_ptr<juce::DocumentWindow> midiProgramChangeLaneWindow;
        std::unique_ptr<juce::DocumentWindow> midiChannelPressureLaneWindow;
        std::unique_ptr<juce::DocumentWindow> midiPolyPressureLaneWindow;
        std::unique_ptr<juce::DocumentWindow> midi14BitControllerLaneWindow;
        std::unique_ptr<juce::DocumentWindow> midiParameterLaneWindow;
        std::unique_ptr<juce::DocumentWindow> rawNotesWindow;
        std::unique_ptr<juce::DocumentWindow> trackManagerWindow;
        std::unique_ptr<juce::DocumentWindow> sequencePickerWindow;
        std::unique_ptr<juce::DocumentWindow> sequenceThoughtsWindow;
        std::unique_ptr<juce::DocumentWindow> renderSettingsWindow;
        std::unique_ptr<juce::DocumentWindow> audioSettingsWindow;
        std::unique_ptr<juce::DocumentWindow> midiInputSettingsWindow;
        std::unique_ptr<juce::DocumentWindow> pendingTakeReviewsWindow;
        std::unique_ptr<juce::DocumentWindow> audioRecorderWindow;
        std::unique_ptr<juce::DocumentWindow> audioClipEditorWindow;
        std::unique_ptr<juce::DocumentWindow> vstPluginManagerWindow;
        std::unique_ptr<juce::DocumentWindow> vstSettingsWindow;
        std::unique_ptr<juce::DocumentWindow> clapSettingsWindow;
        std::unique_ptr<juce::DocumentWindow> clapPluginManagerWindow;
        std::unique_ptr<juce::DocumentWindow> vstHostHelperStatusWindow;
        std::unique_ptr<juce::DocumentWindow> clapHostHelperStatusWindow;
        std::map<int, std::unique_ptr<juce::DocumentWindow>> vstPluginEditorWindows;
        std::map<int, std::unique_ptr<juce::DocumentWindow>> vstEffectEditorWindows;
        std::map<int, std::unique_ptr<juce::DocumentWindow>> clapEffectEditorWindows;
        std::map<int, std::unique_ptr<juce::DocumentWindow>> clapInstrumentEditorWindows;
        std::map<int, int> windowMenuVstInstrumentCommandToTrack;
        std::map<int, int> windowMenuVstEffectCommandToKey;
        std::unique_ptr<juce::DocumentWindow> projectInfoWindow;
        std::unique_ptr<juce::Component> rawNotesContent;
        std::unique_ptr<juce::Component> trackManagerContent;
        std::unique_ptr<juce::Component> audioRecorderContent;
        std::unique_ptr<juce::Component> audioClipEditorContent;
        std::unique_ptr<juce::Component> renderSettingsContent;
        std::unique_ptr<juce::Component> pendingTakeReviewsContent;
        std::unique_ptr<juce::Component> audioSettingsContent;
        std::unique_ptr<juce::Component> midiInputSettingsContent;
        std::unique_ptr<juce::Component> projectInfoContent;
        int pianoRollOpenTrackIndex = -1;
        int audioClipEditorOpenTrackIndex = -1;
        bool pianoRollEditorDirty = false;
        bool suppressPianoRollEditorDirty = false;
        bool suppressTrackComboSwitchPrompt = false;
        bool suppressTrackManagerConsoleFollow = false;
        std::filesystem::path lastPianoRollPreviewMidiPath;
        std::filesystem::path lastPianoRollPreviewWavPath;
        std::vector<mw::core::NoteEvent> lastPianoRollPreviewNotes;
        std::vector<mw::core::AudioClip> lastPianoRollPreviewAudioClips;
        std::vector<std::filesystem::path> generatedPreviewFiles;
        std::unique_ptr<mw::audio::AudioClipRecorder> audioClipRecorder;
        juce::AudioFormatManager audioRecorderTestFormatManager;
        juce::AudioSourcePlayer audioRecorderTestSourcePlayer;
        juce::AudioTransportSource audioRecorderTestTransport;
        std::unique_ptr<juce::AudioFormatReaderSource> audioRecorderTestReaderSource;
        std::filesystem::path audioRecorderTestTempWavPath;
        bool audioRecorderTestActive = false;
        bool audioRecorderTestPlaybackActive = false;

        struct ClapLiveEngineArmedSession
        {
            int trackIndex = -1;
            juce::String trackName;
            std::filesystem::path pluginPath;
            juce::String pluginName;
            juce::String pluginUid;
            std::string stateBase64;
            bool capturedOpenEditorState = false;
            bool liveInstanceOpen = false;
            bool liveStateRestored = false;
            bool liveAudioPortsAvailable = false;
            bool liveStartedProcessing = false;
            int liveProcessedBlocks = 0;
            int liveLastProcessStatus = -1;
            juce::String liveLastProcessStatusText;
            juce::String liveNoteDialectSummary;
            juce::String liveInstanceMessage;
            bool callbackBridgePrepared = false;
            bool callbackDirectOutputEnabled = false;
            int callbackBridgeScheduledEvents = 0;
            int callbackBridgeMaxEventsPerBlock = 0;
            std::int64_t callbackBridgeTotalSamples = 0;
            juce::String callbackBridgeMessage;
            int sampleRate = 48000;
            int channelCount = 2;
            int blockSize = 512;
            int midiNoteCount = 0;
            std::int64_t armedAtMillis = 0;
        };

        std::optional<ClapLiveEngineArmedSession> clapLiveEngineArmedSession;
        std::unique_ptr<mw::clap::ClapLiveInstrumentSession> clapLiveInstrumentSession;
        std::mutex clapLiveSessionProcessMutex;

        struct ClapLiveProjectPreviewEffectSession
        {
            int slotIndex = -1;
            juce::String displayName;
            std::unique_ptr<mw::clap::ClapLiveEffectSession> session;
            std::mutex processMutex;
        };

        std::vector<std::unique_ptr<ClapLiveProjectPreviewEffectSession>> clapLiveSelectedTrackPreviewEffectSessions;
        mw::clap::ClapLiveTrackSessionManager clapLiveProjectTrackSessionManager;
        mw::vst::VstLiveTrackSessionManager vstLiveProjectTrackSessionManager;

        struct VstLiveSelectedTrackEffectSession
        {
            int slotIndex = -1;
            juce::String displayName;
            std::unique_ptr<mw::vst::VstLiveEffectSession> session;
            std::mutex processMutex;
        };

        std::unique_ptr<mw::vst::VstLiveInstrumentSession> vstLiveInstrumentSession;
        std::mutex vstLiveSessionProcessMutex;
        std::vector<std::unique_ptr<VstLiveSelectedTrackEffectSession>> vstLiveSelectedTrackEffectSessions;
        mw::vst::VstLiveDirectPreviewEngine vstLiveDirectPreviewEngine;
        std::uint64_t vstLiveTransportGeneration = 0;
        std::int64_t vstLiveTransportStartSample = 0;
        bool vstLiveDirectPreviewCompletionPollActive = false;
        int vstLiveDirectPreviewCompletionPollGeneration = 0;

        mw::clap::ClapLiveDirectPreviewEngine clapLiveDirectPreviewEngine;
        mw::playback::MixedLiveProjectPreviewEngine mixedLiveProjectPreviewEngine;
        mw::midi::MidiInputCoordinator midiInputCoordinator;
        mw::midi::MidiRecordingSession midiRecordingSession;
        mw::midi::MidiRecordingCountInState midiRecordingCountInState;
        mw::midi::MidiRecordingCountInPlayer midiRecordingCountInPlayer;

        struct MidiRecordingHistoryEntry
        {
            mw::core::StableId projectId = 0;
            mw::core::StableId trackId = 0;
            std::vector<mw::core::NoteEvent> notes;
            std::vector<mw::core::MidiControllerEvent> controllerEvents;
            std::vector<mw::core::MidiControllerEvent> expectedControllerEvents;
            std::vector<mw::core::MidiPitchBendEvent> pitchBendEvents;
            std::vector<mw::core::MidiPitchBendEvent> expectedPitchBendEvents;
            std::vector<mw::core::MidiProgramChangeEvent> programChangeEvents;
            std::vector<mw::core::MidiProgramChangeEvent> expectedProgramChangeEvents;
            std::vector<mw::core::MidiChannelPressureEvent> channelPressureEvents;
            std::vector<mw::core::MidiChannelPressureEvent> expectedChannelPressureEvents;
            std::vector<mw::core::MidiPolyPressureEvent> polyPressureEvents;
            std::vector<mw::core::MidiPolyPressureEvent> expectedPolyPressureEvents;
            std::vector<mw::core::Midi14BitControllerEvent> controller14BitEvents;
            std::vector<mw::core::Midi14BitControllerEvent> expectedController14BitEvents;
            std::vector<mw::core::MidiRpnEvent> rpnEvents;
            std::vector<mw::core::MidiRpnEvent> expectedRpnEvents;
            std::vector<mw::core::MidiNrpnEvent> nrpnEvents;
            std::vector<mw::core::MidiNrpnEvent> expectedNrpnEvents;
            mw::core::PersistentMidiTakeReview pendingTakeReview;
        };

        mw::core::StableId midiRecordingArmedProjectId = 0;
        mw::core::StableId midiRecordingArmedTrackId = 0;
        int midiRecordingArmedTrackIndex = -1;
        std::vector<MidiRecordingHistoryEntry> midiRecordingUndoStack;
        std::vector<MidiRecordingHistoryEntry> midiRecordingRedoStack;
        bool midiRecordingPlaybackPending = false;
        bool midiRecordingOwnsProjectPlayback = false;
        double midiRecordingRequestedStartSeconds = 0.0;
        std::uint64_t midiRecordingFallbackTransportGeneration = 0;
        int midiRecordingCountInBars = 0;
        int midiRecordingQuantizeDivision = 0;
        bool midiRecordingMetronomeEnabled = false;
        bool midiRecordingRecordControllers = false;
        bool midiRecordingRecordPitchBend = false;
        bool midiRecordingRecordProgramChange = false;
        bool midiRecordingRecordChannelPressure = false;
        bool midiRecordingRecordPolyPressure = false;
        bool midiRecordingRecordAdvancedParameters = false;
        bool midiRecordingPunchEnabled = false;
        bool midiRecordingLoopEnabled = false;
        bool midiRecordingLoopTakeReviewEnabled = false;
        mw::core::StableId midiRecordingPunchProjectId = 0;
        std::int64_t midiRecordingPunchInTick = -1;
        std::int64_t midiRecordingPunchOutTick = -1;
        mw::midi::MidiRecordingPunchRunState midiRecordingPunchRunState;
        mw::midi::MidiRecordingLoopRunState midiRecordingLoopRunState;
        mw::midi::MidiRecordingLoopWrapTransaction midiRecordingLoopWrapTransaction;
        std::shared_ptr<mw::midi::MidiLoopCaptureFrameClock> midiLoopCaptureFrameClock
            = std::make_shared<mw::midi::MidiLoopCaptureFrameClock>();
        mw::midi::MidiLoopCapturedMessageMailbox midiLoopCapturedMessages;
        MidiCaptureAsyncDispatcher midiCaptureAsyncDispatcher { *this };
        mw::midi::MidiLoopCaptureOrder midiLoopCaptureOrder;
        mw::midi::MidiLoopWrapHandoff midiLoopCaptureHandoff;
        std::atomic<std::uint64_t> midiLoopCaptureGeneration { 0 };
        mw::midi::MidiLoopCaptureIngressFence midiLoopCaptureIngressFence;
        std::atomic<bool> midiLoopCaptureIngressFailed { false };
        std::deque<mw::playback::LoopWrapAcknowledgement> midiLoopCapturePendingWraps;
        std::uint64_t midiLoopCaptureConsumedWrapSerial = 0;
        std::int64_t midiLoopCapturePlaybackStartTick = 0;
        std::int64_t midiLoopCaptureLastWrapFrame = 0;
        mw::midi::MidiLoopCaptureBoundaryFrames midiLoopCaptureBoundaryFrames;
        std::int64_t midiLoopCaptureLastDispatchedFrame = 0;
        int midiLoopCaptureSampleRate = 48000;
        std::uint64_t midiLoopCapturePreparedEpoch = 0;
        bool midiLoopCapturePumpScheduled = false;
        mw::midi::MidiRecordingLoopTakeReviewState midiRecordingLoopTakeReviewState;
        mw::midi::MidiRecordingLoopCompState midiRecordingLoopCompState;
        std::uint64_t midiRecordingPersistentReviewGeneration = 1000000;
        bool midiRecordingLoopCompModeEnabled = false;
        mw::midi::MidiRecordingSustainPedalMode midiRecordingSustainPedalMode = mw::midi::MidiRecordingSustainPedalMode::Ignore;
        int midiRecordingLoopCompSelectedSegmentIndex = 0;
        bool midiRecordingLoopNoMidiDiagnosticMode = false;
        std::uint16_t midiRecordingLoopSustainDownMask = 0;
        double midiRecordingLoopPendingWrapStartedMs = -1.0;
        int midiRecordingLoopPendingWrapPass = 0;
        juce::String midiRecordingLoopPendingWrapBackend;
        std::vector<mw::core::NoteEvent> midiRecordingLoopAccumulatedNotes;
        std::vector<mw::core::PersistentMidiControllerEvent> midiRecordingLoopAccumulatedControllers;
        std::vector<mw::core::PersistentMidiPitchBendEvent> midiRecordingLoopAccumulatedPitchBends;
        std::vector<mw::core::PersistentMidiProgramChangeEvent> midiRecordingLoopAccumulatedProgramChanges;
        std::vector<mw::core::PersistentMidiChannelPressureEvent> midiRecordingLoopAccumulatedChannelPressures;
        std::vector<mw::core::PersistentMidiPolyPressureEvent> midiRecordingLoopAccumulatedPolyPressures;
        std::vector<mw::core::PersistentMidi14BitControllerEvent> midiRecordingLoopAccumulated14BitControllers;
        std::vector<mw::core::PersistentMidiRpnEvent> midiRecordingLoopAccumulatedRpns;
        std::vector<mw::core::PersistentMidiNrpnEvent> midiRecordingLoopAccumulatedNrpns;
        std::size_t midiRecordingLoopFinalizedHeldNoteCount = 0;
        std::size_t midiRecordingLoopQuantizedStartCount = 0;
        std::size_t midiRecordingLoopBoundaryAdjustmentCount = 0;
        mw::midi::MidiRecordingMetronomeRunState midiRecordingMetronomeRunState;
        std::filesystem::path midiRecordingMetronomeBasePreviewWavPath;
        std::filesystem::path midiRecordingMetronomePreviewWavPath;

        enum class LiveMidiMonitorBackend
        {
            None,
            Vst3,
            Clap
        };

        mutable std::mutex liveMidiRouteMutex;
        bool liveMidiMonitoringActive = false;
        LiveMidiMonitorBackend liveMidiMonitorBackend = LiveMidiMonitorBackend::None;
        mw::core::StableId liveMidiTargetTrackId = 0;
        int liveMidiTargetTrackIndex = -1;
        mw::playback::PlaybackTransportCoordinator playbackTransportCoordinator;
        std::uint64_t clapLiveTransportGeneration = 0;
        std::int64_t clapLiveTransportStartSample = 0;
        bool clapLiveDirectPreviewProjectMode = false;
        bool clapLiveDirectPreviewCompletionPollActive = false;
        int clapLiveDirectPreviewCompletionPollGeneration = 0;
        double audioRecorderMicGainDb = 0.0;
        bool audioRecorderTrackLiveEffectEnabled = false;
        mw::core::StableId audioRecorderTrackLiveEffectTargetId = 0;
        float audioRecorderTestPlaybackGain = 1.0f;
        std::optional<std::filesystem::path> audioRecordingSessionFolderPath;
        std::filesystem::path selectedAlbumArtPath;
        std::filesystem::path activeRecordingTempWavPath;
        std::filesystem::path activeRecordingSourceWavPath;
        std::optional<std::filesystem::path> activeRecordingProjectFolder;
        bool audioRecordingTakeStopped = false;
        bool audioRecordingTakeDirty = false;
        bool audioRecorderPausedStartOverPromptOpen = false;
        double activeRecordingSampleRate = 48000.0;
        int activeRecordingChannelCount = 1;
        long long activeRecordingStartTick = 0;
        int activeRecordingSequenceNumber = 1;
        int activeRecordingTrackIndex = -1;
        double lastPianoRollPreviewDurationBeats = 0.0;
        double lastPianoRollPreviewTempoBpm = 120.0;
        bool pianoRollPreviewPaused = false;
        int lastPianoRollPreviewScope = 0; // 0 Piano Roll, 1 selected track, 2 active sequence, 3 project, 4 AudioClip Editor
        int lastAudioClipEditorPreviewClipId = 0;
        long long lastAudioClipEditorPreviewStartSamples = 0;
        long long lastAudioClipEditorPreviewEndSamples = 0;
        bool lastAudioClipEditorPreviewFullSource = false;
        double pendingPianoRollPreviewStartSeconds = 0.0;
        std::unique_ptr<juce::Component> pianoRollContent;
        std::unique_ptr<juce::Component> pianoRollPreviewPlayerContent;
        int currentThemePresetId = 1;
        std::vector<std::filesystem::path> themePresetFiles;

        struct ImportSectionInfo
        {
            int id = 0;
            juce::String name;
            std::filesystem::path sourcePath;
            std::int64_t startTick = 0;
            std::int64_t endTick = 0;
            std::vector<int> trackNumbers;
            bool isLayer = false;
            juce::String createdBy = "manual";
            juce::String notes;
            bool locked = false;
        };

        std::vector<ImportSectionInfo> importSections;
        int activeImportSectionIndex = -1;
        int sequenceMapFirstIndex = 0;
        int sequenceMapStartBeat = 0;
        int sequenceMapBeatWindow = 0;
        int trackManagerFilterId = 1;
        bool shortenImportedTrackNames = false;
        bool suppressSequenceThoughtsChange = false;
        std::map<int, juce::Colour> sequenceColourOverrides;

        struct TrackManagerUndoState
        {
            mw::core::Project project;
            std::vector<ImportSectionInfo> importSections;
            std::map<int, juce::Colour> sequenceColourOverrides;
            int activeImportSectionIndex = -1;
            int sequenceMapFirstIndex = 0;
            int sequenceMapStartBeat = 0;
            int sequenceMapBeatWindow = 0;
            mw::core::TrackSelectionSnapshot trackSelection;
            juce::String label;
        };

        std::vector<TrackManagerUndoState> trackManagerUndoStack;
        std::vector<TrackManagerUndoState> trackManagerRedoStack;

        bool trackManagerEditorDirty = false;
        juce::String trackManagerDirtyReason;
        bool trackManagerSessionProjectWasDirty = false;
        std::optional<mw::core::Project> trackManagerSessionProjectSnapshot;
        std::vector<ImportSectionInfo> trackManagerSessionImportSectionsSnapshot;
        std::map<int, juce::Colour> trackManagerSessionColourOverridesSnapshot;
        int trackManagerSessionActiveImportSectionIndexSnapshot = -1;
        int trackManagerSessionSequenceMapFirstIndexSnapshot = 0;
        int trackManagerSessionSequenceMapStartBeatSnapshot = 0;
        int trackManagerSessionSequenceMapBeatWindowSnapshot = 0;
        std::vector<int> trackManagerExternalTrackStateUpdates;
        bool trackManagerExternalProjectDirtyWhileEditing = false;

        std::unique_ptr<juce::DocumentWindow> sequenceColorWindow;
        std::unique_ptr<juce::Component> sequenceColorContent;
        bool helperBubblesEnabled = true;
        bool vstCompatibilityWarningsEnabled = true;
        bool vstSafePluginUiMode = false;
        int vstWarningStyleId = 1;
        int vstMaxOpenPluginWindows = 4;
        bool pluginExperimentalWarningAcknowledged = false;
        bool pluginExperimentalWarningWindowOpen = false;
        bool clapCompatibilityWarningsEnabled = true;
        bool clapSafePluginUiMode = false;
        int clapMaxOpenPluginWindows = 4;
        mw::vst::GraphicsProfile vstGraphicsProfile;
        VstHostHelperStatusSnapshot vstHostHelperStatus;
        VstHostHelperStatusSnapshot clapHostHelperStatus;
        HelperTooltipLookAndFeel helperTooltipLookAndFeel;
        std::unique_ptr<juce::TooltipWindow> helperTooltipWindow;

        std::vector<std::filesystem::path> detectedSoundFonts;
        std::vector<std::filesystem::path> detectedSfzFiles;
        std::vector<mw::vst::VstPluginDescriptor> detectedVstPlugins;
        std::vector<mw::clap::ClapPluginDescriptor> detectedClapPlugins;
        std::vector<mw::audio::SoundFontPreset> detectedPresets;
        std::optional<mw::core::Project> currentProject;
        std::optional<std::filesystem::path> currentProjectFilePath;
        std::optional<std::filesystem::path> currentProjectFolderPath;
        bool projectDirty = false;
        bool suppressDirtyTracking = false;
        int appliedProjectBackendId = 1;

        std::atomic<bool> renderingInProgress { false };
        std::atomic<bool> cancelRenderRequested { false };
        std::thread renderThread;
        const std::shared_ptr<std::atomic<bool>> acceptUiUpdates = std::make_shared<std::atomic<bool>>(true);
        template<class Work>
        void postWhileOpen(Work work) const
        {
            juce::MessageManager::callAsync([alive = acceptUiUpdates, work = std::move(work)]() mutable
            {
                if (alive->load()) work();
            });
        }

        std::unique_ptr<juce::FileChooser> activeFileChooser;
    };
}
