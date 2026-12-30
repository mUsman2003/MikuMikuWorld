#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "TempoDetect/TempoDetectTypes.h"

namespace MikuMikuWorld
{
	namespace TempoDetect
	{
		class GLTempoInferenceSession;
	}
	class ScoreContext;
	class ScoreEditorTimeline;

	struct TimingAnchor
	{
		int id{ 0 };
		double beat{ 0.0 };
		double bpm{ 160.0 };
		double meter{ 4.0 };
	};

	struct TimingDraft
	{
		// Audio time (in seconds) of chart beat 0 (Beat 1).
		// MMW4A sign convention: draft.offsetS = -(workingData.musicOffset / 1000.0)
		double offsetS{ 0.0 };
		std::vector<TimingAnchor> anchors;
		std::unordered_set<int> bridgeIds;
	};

	struct TimingShiftInfo
	{
		int affectedCount{ 0 };
		double minShiftMs{ 0.0 };
		double maxShiftMs{ 0.0 };
		bool notesOnly{ true };
	};

	struct TimingPreviewState
	{
		enum class Kind : int
		{
			None = 0,
			Fit = 1,
			Detect = 2
		};

		Kind kind{ Kind::None };
		int sectionIndex{ 0 };
		double proposedBpm{ 0.0 };
		int matchedBeats{ 0 };
		int clickCount{ 0 };
		int peakCount{ 0 };
		bool hasMedianError{ false };
		double medianErrorMs{ 0.0 };
		TimingDraft baseDraft{};    // Draft at the moment preview started (for Lock switching / 0.5x / 2x)
		TimingDraft previewDraft{}; // Active preview draft
		double rawFittedBpm{ 0.0 };
		double rawStartTimeS{ 0.0 };
	};

	struct CachedTimingAnalysis
	{
		const int16_t* sourcePtr{ nullptr };
		uint64_t sourceFrameCount{ 0 };
		uint32_t sourceSampleRate{ 0 };
		double durationS{ 0.0 };

		// Waveform peak pyramid (mono max-abs in [0, 1])
		static constexpr double HI_RATE_HZ = 200.0; // 5 ms bins
		static constexpr double LO_RATE_HZ = 25.0;  // 40 ms overview bins
		std::vector<float> waveHi;
		std::vector<float> waveLo;

		// Detected onset peaks (100 Hz multi-band flux + parabolic refinement)
		std::vector<double> peakTimesS;
		std::vector<double> peakStrengths;
		bool valid{ false };
	};

	struct TapTempoEstimate
	{
		double bpm{ 0.0 };
		double snappedBpm{ 0.0 };
		double sigmaMs{ 0.0 };
		int tapCount{ 0 };
		int inlierCount{ 0 };
	};

	class TapTempoSession
	{
	  private:
		std::vector<double> samples;
		std::vector<double> wallSamples;
		double lastWallS{ -1.0 };
		int lastMode{ -1 }; // 0 = wall, 1 = audio

	  public:
		bool isActive() const { return !samples.empty(); }
		int count() const { return static_cast<int>(samples.size()); }
		void reset();
		TapTempoEstimate tap(double wallTimeS, bool hasAudioTime, double unwrappedAudioS, double& outClickReturnDelayS);
	};

	class TimingEditorWindow
	{
	  private:
		struct HistorySnapshot
		{
			TimingDraft draft;
			int selectedId{ 0 };
		};

		enum class DragMode : int
		{
			None = 0,
			Flag = 1,
			Barline = 2,
			Playhead = 3,
			LoopStart = 4,
			LoopEnd = 5,
			Overview = 6,
			Pan = 7
		};

		bool openModal{ false };
		bool isOpen{ false };

		// Original opening state for cancel/restore & shift computation
		double origOffsetS{ 0.0 };
		float savedMusicOffsetMs{ 0.0f };
		bool savedAudioOffsetActive{ false };
		TimingDraft origDraft{};

		// Active draft & 100-entry draft-only history
		TimingDraft draft{};
		std::vector<HistorySnapshot> undoStack;
		std::vector<HistorySnapshot> redoStack;
		int selectedAnchorId{ 0 };
		int nextAnchorId{ 100 };

		// Options
		bool lockLaterTimes{ true }; // true = Times, false = Beats
		bool clicksEnabled{ true };
		bool snapEnabled{ true };
		int snapTargetIndex{ 0 }; // 0=1, 1=1/2, 2=1/3, 3=1/4, 4=1/6, 5=1/8, 6=Detected
		float playbackSpeed{ 1.0f }; // 0.5, 0.75, 1.0

		// Playback & Loop
		bool playing{ false };
		bool musicActuallyStarted{ false };
		double playheadAudioS{ 0.0 };
		double playStartAudioS{ 0.0 };
		double playStartEngineS{ 0.0 };
		double lastClickScheduledAudioS{ -1e9 };
		bool loopEnabled{ false };
		double loopStartS{ 0.0 };
		double loopEndS{ 4.0 };
		double unwrappedTapAudioS{ 0.0 };
		double lastTapWallS{ -100.0 };
		double tapClickReturnDelayS{ 1.5 };

		// Viewport (audio seconds)
		double viewStartS{ 0.0 };
		double pxPerSecond{ 120.0 };

		// Input buffers (synced when selection/draft changes)
		int syncedAnchorId{ -1 };
		int syncedDraftRevision{ -1 };
		int draftRevision{ 0 };
		std::string timeInputBuf;
		std::string beatInputBuf;
		std::string bpmInputBuf;
		std::string meterInputBuf;
		std::string offsetInputBuf;

		// Status & Feedback
		std::string statusMessage;
		int statusSeverity{ 0 }; // 0 = info, 1 = warning, 2 = error

		// Preview state (Fit / Detect)
		TimingPreviewState preview{};

		// Tap Tempo
		TapTempoSession tapSession{};
		TapTempoEstimate lastTapEstimate{};
		bool hasTapEstimate{ false };

		// Analysis cache (recomputed only when musicBuffer changes)
		CachedTimingAnalysis analysis{};
		std::vector<double> chartNoteBeats;

		// Pointer drag state
		DragMode dragMode{ DragMode::None };
		TimingDraft dragBaseDraft{};
		int dragAnchorIndex{ -1 };
		double dragBarBeat{ 0.0 };
		double dragStartMouseX{ 0.0 };
		double dragStartViewS{ 0.0 };
		double dragStartTimeS{ 0.0 };

		// Context menu target
		bool openCanvasCtxMenu{ false };
		double ctxTargetAudioS{ 0.0 };
		double ctxTargetBeat{ 0.0 };
		int ctxTargetFlagIdx{ -1 };

		// Selected onset tick for J/K navigation (when paused)
		bool hasSelectedTickTarget{ false };
		double selectedTickTimeS{ 0.0 };

		// Async ML tempo detection state (AGPL-3.0-or-later port of next-sekai-editor-experiments)
		enum class MLStage : int
		{
			Idle = 0,
			PrepAsync = 1,
			GpuInfer = 2,
			DecodeAsync = 3,
			Done = 4,
			Error = 5
		};
		enum class PendingMLAction : int
		{
			None = 0,
			Detect = 1,
			Fit = 2
		};
		std::shared_ptr<TempoDetect::ModelBundle> loadedBundle;
		TempoDetect::CachedTimingModel mlModel{};
		std::thread mlThread;
		std::atomic<bool> mlCancel{ false };
		std::atomic<int> mlStage{ static_cast<int>(MLStage::Idle) };
		std::atomic<float> mlProgress{ 0.0f };
		std::mutex mlMutex;
		std::string mlStatusText;
		std::string mlErrorText;
		TempoDetect::LogMelResult mlPendingMel{};
		TempoDetect::InferenceLogits mlPendingLogits{};
		std::vector<float> mlPendingMono;
		int mlPendingSampleRate{ 0 };
		const int16_t* mlSourcePtr{ nullptr };
		uint64_t mlSourceFrameCount{ 0 };
		uint32_t mlSourceSampleRate{ 0 };
		double mlSourceDurationS{ 0.0 };
		std::unique_ptr<TempoDetect::GLTempoInferenceSession> glSession;
		PendingMLAction pendingMlAction{ PendingMLAction::None };

		bool isMlModelValidFor(const ScoreContext& context) const;
		void startMlAnalysis(const ScoreContext& context, PendingMLAction action);
		void cancelMlAnalysis();
		void pollMlAnalysis(const ScoreContext& context);
		void finishDetectWithModel();
		void finishFitWithModel(bool fromToggle);

		void ensureAnalysis(const ScoreContext& context);
		void refreshInputBuffers(const TimingDraft& activeDraft);
		int findSelectedIndex(const TimingDraft& d) const;
		void commitDraft(const TimingDraft& nextDraft, int newSelectedId, const std::string& feedback = "");
		void draftUndo();
		void draftRedo();
		void cancelPreview();

		void startPlayback(ScoreContext& context);
		void stopPlayback(ScoreContext& context);
		void seekAudio(ScoreContext& context, double audioS);
		void updatePlaybackAndClicks(ScoreContext& context);
		void handleTap(ScoreContext& context);

		void runDetect();
		void runFit(bool fromToggle = false);
		void rebuildFitPreview();
		void applyPreview();

		void applyToScore(ScoreContext& context, ScoreEditorTimeline& timeline);
		void restoreAudio(ScoreContext& context);

		void drawTransportBar(ScoreContext& context);
		void drawOverviewStrip(float width, float height);
		void drawMainCanvas(ScoreContext& context, float width, float height);
		void drawSectionsAndInspector(ScoreContext& context, float width);

	  public:
		TimingEditorWindow();
		~TimingEditorWindow();

		bool isModalOpen() const { return isOpen; }
		void openForContext(ScoreContext& context, ScoreEditorTimeline& timeline);
		void closeAndRestore(ScoreContext& context);
		void update(ScoreContext& context, ScoreEditorTimeline& timeline);
	};
}
