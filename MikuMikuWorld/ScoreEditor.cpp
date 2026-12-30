#include <filesystem>

#include <Windows.h>
#include <ImGui/imgui_internal.h>

#include "Application.h"
#include "ApplicationConfiguration.h"
#include "Constants.h"
#include "File.h"
#include "IconsFontAwesome5.h"
#include "ImGuiManager.h"
#include "UI.h"
#include "Utilities.h"

using nlohmann::json;
using namespace std::string_literals;

namespace MikuMikuWorld
{
	static MultiInputBinding *timelineModeBindings[] = {
		&config.input.timelineSelect,        &config.input.timelineTap,
		&config.input.timelineHold,          &config.input.timelineHoldMid,
		nullptr,                             nullptr,
		nullptr,                             nullptr,
		&config.input.timelineBpm,           &config.input.timelineTimeSkip,
		&config.input.timelineHider,         &config.input.timelineConnectorHider,
		&config.input.timelineTimeSignature, &config.input.timelineSpeedChange,
	};

	static constexpr const char *TOOLBAR_HOLD_STEP_NAMES[] = {"normal", "hidden", "skip"};

	ScoreEditor::ScoreEditor()
	{
		renderer = std::make_unique<Renderer>();

		context.audio.initializeAudioEngine();
		context.audio.setMasterVolume(config.masterVolume);
		context.audio.setMusicVolume(config.bgmVolume);
		context.audio.setSoundEffectsVolume(config.seVolume);
		context.audio.setMetronomeVolume(config.metronomeVolume);
		context.audio.loadSoundEffects();
		context.audio.setSoundEffectsProfileIndex(config.seProfileIndex);

		timeline.setDivision(config.division);
		timeline.setZoom(config.zoom);
		timeline.setSnapMode(config.snapMode);

		context.onClipboardCopy = [this](const std::string& text)
		{
			timeline.copySelectionWithPreview(text, &copyHistoryManager);
		};

		autoSavePath = Application::getAppDir() + "auto_save";
		autoSaveTimer.reset();
	}

	void ScoreEditor::writeSettings()
	{
		config.masterVolume = context.audio.getMasterVolume();
		config.bgmVolume = context.audio.getMusicVolume();
		config.seVolume = context.audio.getSoundEffectsVolume();
		config.metronomeVolume = context.audio.getMetronomeVolume();

		config.division = timeline.getDivision();
		config.zoom = timeline.getZoom();
		config.snapMode = timeline.getSnapMode();
	}

	void ScoreEditor::uninitialize()
	{
		timingEditorWindow.closeAndRestore(context);
		sonolusImporter.shutdown();
		context.audio.uninitializeAudioEngine();
		timeline.background.dispose();
	}

	std::string_view ScoreEditor::getWorkingFilename() const
	{
		return context.workingData.filename;
	}

	bool ScoreEditor::isUpToDate() const
	{
		return context.upToDate;
	}

	void ScoreEditor::update()
	{
		ImGui::SetKeyOwner(ImGuiKey_Tab, ImGui::GetID("##layer_tab_nav"), ImGuiInputFlags_LockThisFrame);

		drawMenubar();

		drawToolbar();

		if (!ImGui::GetIO().WantTextInput && !timingEditorWindow.isModalOpen())
		{
			if (ImGui::IsAnyPressed(config.input.create))
			{
				Application::windowState.resetting = true;
			}
			if (ImGui::IsAnyPressed(config.input.open))
			{
				Application::windowState.resetting = true;
				Application::windowState.shouldPickScore = true;
			}
			if (ImGui::IsAnyPressed(config.input.openSettings))
			{
				settingsWindow.open = true;
			}
			if (ImGui::IsAnyPressed(config.input.openHelp))
			{
				help();
			}
			if (ImGui::IsAnyPressed(config.input.save))
			{
				trySave(context.workingData.filename);
			}
			if (ImGui::IsAnyPressed(config.input.saveAs))
			{
				saveAs();
			}
			if (ImGui::IsAnyPressed(config.input.togglePlayback))
			{
				timeline.setPlaying(context, !timeline.isPlaying());
			}
			if (ImGui::IsAnyPressed(config.input.stop))
			{
				timeline.stopPlaying(context);
			}
			if (ImGui::IsAnyPressed(config.input.previousTick, true))
			{
				timeline.previousTick(context);
			}
			if (ImGui::IsAnyPressed(config.input.nextTick, true))
			{
				timeline.nextTick(context);
			}
			if (ImGui::IsAnyPressed(config.input.selectAll))
			{
				context.selectAll();
			}
			if (ImGui::IsAnyPressed(config.input.deleteSelection))
			{
				context.deleteSelection(context.selectedNotes, context.selectedSpeedChanges, context.selectedTimeSkips, context.selectedHiders);
			}
			if (ImGui::IsAnyPressed(config.input.cutSelection))
			{
				context.cutSelection();
			}
			if ((ImGui::GetIO().KeyMods == (ImGuiMod_Ctrl | ImGuiMod_Shift)) && ImGui::IsKeyPressed(ImGuiKey_C))
			{
				copyHistoryWindow.open = true;
			}
			if (ImGui::IsAnyPressed(config.input.copySelection))
			{
				context.copySelection();
			}
			if (ImGui::IsAnyPressed(config.input.paste))
			{
				context.paste(false);
			}
			if (ImGui::IsAnyPressed(config.input.flipPaste))
			{
				context.paste(true);
			}
			if (ImGui::IsAnyPressed(config.input.cancelPaste))
			{
				context.cancelPaste();
			}
			if (ImGui::IsAnyPressed(config.input.duplicate))
			{
				context.duplicateSelection(false);
			}
			if (ImGui::IsAnyPressed(config.input.flipDuplicate))
			{
				context.duplicateSelection(true);
			}
			if (ImGui::IsAnyPressed(config.input.flip))
			{
				context.flipSelection();
			}
			if (ImGui::IsAnyPressed(config.input.mirror))
			{
				context.mirrorSelection();
			}
			if (ImGui::IsAnyPressed(config.input.clamp))
			{
				context.clampSelection();
			}
			if (ImGui::IsAnyPressed(config.input.spread))
			{
				context.spreadSelection();
			}
			if (ImGui::IsAnyPressed(config.input.align) && context.selectionCanAlign())
			{
				context.alignSelection();
			}
			if (ImGui::IsAnyPressed(config.input.group) && context.selectionCanGroup())
			{
				context.groupSelection();
			}
			if (ImGui::IsAnyPressed(config.input.ungroup) && context.selectionCanUngroup())
			{
				context.ungroupSelection();
			}
			const auto* tabData = ImGui::GetKeyData(ImGuiKey_Tab);
			if (tabData && tabData->Down && tabData->DownDuration == 0.0f)
			{
				if (ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt)
				{
					context.showAllLayers = !context.showAllLayers;
				}
				else if (!ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt)
				{
					if (!context.score.layers.empty())
					{
						int layerCount = static_cast<int>(context.score.layers.size());
						if (ImGui::GetIO().KeyShift)
						{
							context.selectedLayer = (context.selectedLayer - 1 + layerCount) % layerCount;
						}
						else
						{
							context.selectedLayer = (context.selectedLayer + 1) % layerCount;
						}
					}
				}
			}
			else if (ImGui::IsAnyPressed(config.input.toggleShowAllLayers))
			{
				context.showAllLayers = !context.showAllLayers;
			}
			if (ImGui::IsAnyPressed(config.input.quantize))
			{
				timeline.quantizeSelection();
			}
			if (ImGui::IsAnyPressed(config.input.undo))
			{
				context.undo();
			}
			if (ImGui::IsAnyPressed(config.input.redo))
			{
				context.redo();
			}
			if (ImGui::IsAnyPressed(config.input.zoomOut, true))
			{
				timeline.setZoom(timeline.getZoom() - 0.10f);
			}
			if (ImGui::IsAnyPressed(config.input.zoomIn, true))
			{
				timeline.setZoom(timeline.getZoom() + 0.10f);
			}
			if (ImGui::IsAnyPressed(config.input.shrinkDown))
			{
				context.shrinkSelection(Direction::Down);
			}
			if (ImGui::IsAnyPressed(config.input.shrinkUp))
			{
				context.shrinkSelection(Direction::Up);
			}
			if (ImGui::IsAnyPressed(config.input.connectHolds))
			{
				context.connectHoldsInSelection();
			}
			if (ImGui::IsAnyPressed(config.input.splitHold))
			{
				context.splitHoldInSelection();
			}
			if (ImGui::IsAnyPressed(config.input.lerpSpeedChanges))
			{
				context.lerpSpeedChanges(timeline.getDivision());
			}

			float speedDiff = 0.0f;
			bool speedChanged = false;
			edit.speedChangeInterpolation = ImGui::IsAnyDown(config.input.speedChangeEnableEasing) || ImGui::IsKeyDown(ImGuiKey_Y);
			edit.speedChangeSpeedProduct = edit.speedChangeInterpolation;
			edit.hiderInterpolation = edit.speedChangeInterpolation;
			edit.isConnectorHider = false;

			if (speedChanged && !context.selectedSpeedChanges.empty())
			{
				Score prev = context.score;
				for (const auto id : context.selectedSpeedChanges)
				{
					context.score.speedChanges.at(id).speed += speedDiff;
					context.score.speedChanges.at(id).speed = std::round(context.score.speedChanges.at(id).speed * 1000.0f) / 1000.0f;
					if (std::abs(context.score.speedChanges.at(id).speed) < 1e-6f) context.score.speedChanges.at(id).speed = 0.0f;
				}
				context.pushHistory("Modify speed change value", prev, context.score);
			}




			for (int i = 0; i < (int)TimelineMode::TimelineModeMax; ++i)
			{
				if (timelineModeBindings[i] && ImGui::IsAnyPressed(*timelineModeBindings[i]))
				{
					timeline.changeMode((TimelineMode)i);
				}
			}
		}

		timeline.laneWidth = config.timelineWidth;
		timeline.notesHeight = config.matchNoteHeightToLaneWidth ? config.timelineWidth : config.notesHeight;

		if (config.backgroundBrightness != timeline.background.getBrightness())
		{
			timeline.background.setBrightness(config.backgroundBrightness);
		}

		if (settingsWindow.isBackgroundChangePending)
		{
			static const std::string defaultBackgroundPath = Application::getAppDir() + R"(res\textures\default.png)";
			timeline.background.load(config.backgroundImage.empty() ? defaultBackgroundPath
									 : config.backgroundImage);
			settingsWindow.isBackgroundChangePending = false;
		}

		if (config.seProfileIndex != context.audio.getSoundEffectsProfileIndex())
		{
			context.audio.stopSoundEffects(false);
			context.audio.setSoundEffectsProfileIndex(config.seProfileIndex);
		}

		if (propertiesWindow.isPendingLoadMusic)
		{
			const auto &currentScoreFileName = context.workingData.filename;
			auto it = std::find_if(config.recentFiles.begin(), config.recentFiles.end(), [currentScoreFileName](const auto &elem)
			{
				return elem.first == currentScoreFileName;
			});
			if (it != config.recentFiles.end())
			{
				it->second = context.workingData.musicFilename;
			}

			// This function updates context.workingData.musicFilename
			loadMusic(propertiesWindow.pendingLoadMusicFilename);
			propertiesWindow.pendingLoadMusicFilename.clear();
			propertiesWindow.isPendingLoadMusic = false;
		}

		context.isLoadingScore = false;

		if (config.autoSaveEnabled && autoSaveTimer.elapsedMinutes() >= config.autoSaveInterval)
		{
			autoSave();
			autoSaveTimer.reset();
		}

		if (recentFileNotFoundDialog.update() == DialogResult::Yes)
		{
			if (isArrayIndexInBounds(recentFileNotFoundDialog.removeIndex, config.recentFiles))
			{
				config.recentFiles.erase(config.recentFiles.begin() +
										 recentFileNotFoundDialog.removeIndex);
			}
		}

		settingsWindow.update(context);
		aboutDialog.update();

		if (config.firstRun)
		{
			firstLaunchDialog.open = true;
			config.firstRun = false;
		}

		if (firstLaunchDialog.update() == DialogResult::Yes)
		{
			help();
		}

		SonolusImportedFiles sonolusFiles{};
		if (sonolusImporter.updateModal(sonolusFiles))
		{
			bool proceed = true;
			if (!context.upToDate)
			{
				auto res = IO::messageBox(
					APP_NAME,
					"Current chart has unsaved changes. Save before loading the downloaded Sonolus chart?",
					IO::MessageBoxButtons::YesNoCancel,
					IO::MessageBoxIcon::Warning);
				if (res == IO::MessageBoxResult::Yes)
					trySave(context.workingData.filename);
				else if (res == IO::MessageBoxResult::Cancel)
					proceed = false;
			}
			if (proceed)
			{
				loadScore(sonolusFiles.chartPath);
				context.workingData.musicFilename = sonolusFiles.bgmPath;
				auto it = std::find_if(config.recentFiles.begin(), config.recentFiles.end(),
					[&](const auto& elem) { return elem.first == sonolusFiles.chartPath; });
				if (it != config.recentFiles.end())
					it->second = sonolusFiles.bgmPath;
				propertiesWindow.pendingLoadMusicFilename = sonolusFiles.bgmPath;
				propertiesWindow.isPendingLoadMusic = true;
				previewWindow.resetIntroDefaults();

				if (sonolusFiles.hasRating && !sonolusFiles.rating.empty())
				{
					previewWindow.setIntroLevelOverride(context.workingData.filename, sonolusFiles.rating);
				}
				if (!sonolusFiles.coverPath.empty())
				{
					previewWindow.setIntroCoverPath(sonolusFiles.coverPath);
				}
				if (!sonolusFiles.bgImagePath.empty())
				{
					config.previewDrawBackground = true;
					config.previewBackgroundImage = sonolusFiles.bgImagePath;
					if (sonolusFiles.hasBgConfig)
					{
						config.previewBackgroundBlur = std::clamp(sonolusFiles.bgBlur, 0.0f, 1.0f);
						config.previewBackgroundMask = Color{
							sonolusFiles.bgMask[0],
							sonolusFiles.bgMask[1],
							sonolusFiles.bgMask[2],
							sonolusFiles.bgMask[3]
						};
					}
					previewWindow.resetCustomBgDefaultsSync();
				}
			}
		}

		ImGui::Begin(IMGUI_TITLE(ICON_FA_MUSIC, "notes_timeline"),
					 NULL,
					 ImGuiWindowFlags_Static | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		timeline.update(context, edit);
		ImGui::End();

		if (config.debugEnabled)
		{
			debugWindow.update(context, timeline);
		}

		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_ALIGN_LEFT, "chart_properties"),
						 NULL,
						 ImGuiWindowFlags_Static))
		{
			propertiesWindow.update(context);
		}
		ImGui::End();

		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_WRENCH, "note_properties"),
						 NULL,
						 ImGuiWindowFlags_Static))
		{
			notePropertiesWindow.update(context);
		}
		ImGui::End();

		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_WRENCH, "options"),
						 NULL,
						 ImGuiWindowFlags_Static))
		{
			optionsWindow.update(context, edit);
		}
		ImGui::End();

		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_DRAFTING_COMPASS, "presets"),
						 NULL,
						 ImGuiWindowFlags_Static))
		{
			presetsWindow.update(context, presetManager);
		}
		ImGui::End();

		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_LAYER_GROUP, "layers"),
						 NULL,
						 ImGuiWindowFlags_Static))
		{
			layersWindow.update(context);
		}
		ImGui::End();

		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_LOCATION_ARROW, "waypoints"),
						 NULL,
						 ImGuiWindowFlags_Static))
		{
			waypointsWindow.update(context, timeline);
		}
		ImGui::End();

		copyHistoryWindow.update(context, presetManager, copyHistoryManager, &timeline);
		timingEditorWindow.update(context, timeline);

		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_PLAY, "game_preview"),
						 NULL,
						 ImGuiWindowFlags_Static))
		{
			previewWindow.update(context, timeline, renderer);
		}
		ImGui::End();

		if (ImGuiManager::startupFocusTimelineFrames > 0)
		{
			ImGuiWindow* timelineWin = ImGui::FindWindowByName(IMGUI_TITLE(ICON_FA_MUSIC, "notes_timeline"));
			if (timelineWin)
			{
				if (timelineWin->DockNode)
				{
					timelineWin->DockNode->SelectedTabId = timelineWin->TabId;
					if (timelineWin->DockNode->TabBar)
					{
						timelineWin->DockNode->TabBar->SelectedTabId = timelineWin->TabId;
						timelineWin->DockNode->TabBar->NextSelectedTabId = timelineWin->TabId;
					}
				}
				ImGui::FocusWindow(timelineWin);
			}
			--ImGuiManager::startupFocusTimelineFrames;
		}

#ifdef DEBUG
		if (showImGuiDemoWindow)
			ImGui::ShowDemoWindow(&showImGuiDemoWindow);
#endif
	}

	void ScoreEditor::updateRecentFilesList(const std::string &entry)
	{
		// Top out the recent file list
		while (config.recentFiles.size() >= maxRecentFilesEntries)
		{
			config.recentFiles.pop_back();
		}

		// Move the loaded file to the top of the recent files list
		auto it = std::ranges::find_if(config.recentFiles, [entry](const auto &elem)
		{
			return elem.first == entry;
		});

		if (it != config.recentFiles.end())
		{
			context.workingData.musicFilename = it->second;
			std::rotate(config.recentFiles.begin(), it, it + 1);
		}
		else
		{
			config.recentFiles.insert(config.recentFiles.begin(), std::make_pair(entry, context.workingData.musicFilename));
		}

		propertiesWindow.pendingLoadMusicFilename = context.workingData.musicFilename;
		propertiesWindow.isPendingLoadMusic = true;
	}

	void ScoreEditor::create()
	{
		timeline.setPlaying(context, false);

		context.score = {};
		context.workingData = {};
		context.history.clear();
		context.scoreStats.resetStats();
		context.audio.disposeMusic();
		context.waveformL.clear();
		context.waveformR.clear();
		context.clearSelection();
		context.selectedLayer = 0;

		// New score; nothing to save
		context.upToDate = true;
		previewWindow.resetIntroDefaults();

		timeline.calculateMaxOffsetFromScore(context.score);
		UI::setWindowTitle(windowUntitled);
	}

	namespace
	{
		std::string stripAutosaveSuffix(const std::string& filename)
		{
			if (filename.empty())
				return filename;

			std::filesystem::path p(filename);
			std::string stem = p.stem().string();
			bool changed = false;

			while (true)
			{
				std::string lowerStem = stem;
				std::transform(lowerStem.begin(), lowerStem.end(), lowerStem.begin(),
				               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

				constexpr const char* suffix1 = "_autosave";
				constexpr size_t len1 = 9;
				constexpr const char* suffix2 = "autosave";
				constexpr size_t len2 = 8;

				if (lowerStem.size() > len1 && lowerStem.compare(lowerStem.size() - len1, len1, suffix1) == 0)
				{
					stem.erase(stem.size() - len1);
					changed = true;
				}
				else if (lowerStem.size() > len2 && lowerStem.compare(lowerStem.size() - len2, len2, suffix2) == 0)
				{
					stem.erase(stem.size() - len2);
					changed = true;
				}
				else
				{
					break;
				}
			}

			if (!changed)
				return filename;

			return (p.parent_path() / (stem + p.extension().string())).string();
		}
	}

	void ScoreEditor::loadScore(const std::string filename)
	{
		if (!IO::File::exists(filename))
		{
			return;
		}

		context.isLoadingScore = true;

		// Backup next note ID in case of an import failure
		const auto nextNoteIdBackup = nextNoteID;

		// Backup next high-speed ID in case of an import failure
		const auto nextSpeedChangeIDBackup = nextSpeedChangeID;

		try
		{
			context.clearSelection();
			context.selectedLayer = 0;
			context.history.clear();
			context.score = deserializeScore(filename);

			// If loading an autosave file (e.g. "Chart_autosave.gz"), target the non-autosave file on manual save
			// so Save writes to "Chart.gz" and AutoSave continues writing to "Chart_autosave.gz"
			const std::string targetFilename = stripAutosaveSuffix(filename);
			context.workingData = EditorScoreData(context.score.metadata, targetFilename);
			context.scoreStats.calculateStats(context.score, context.cursorTick);
			timeline.calculateMaxOffsetFromScore(context.score);
			context.audio.setMusicOffset(context.getTimeAtCurrentTick(), context.workingData.musicOffset);

			// Just loaded an existing score; mark dirty if loaded from an autosave so user knows to save back to main chart
			context.upToDate = (targetFilename == filename);

			UI::setWindowTitle((context.workingData.filename.size()
								? IO::File::getFilename(context.workingData.filename)
								: windowUntitled));
		}
		catch (const std::exception &error)
		{
			nextNoteID = nextNoteIdBackup;
			nextSpeedChangeID = nextSpeedChangeIDBackup;
			const auto errorMessage = IO::formatString("%s\n%s: %s\n%s: %s",
													   getString("error_load_score_file"),
													   getString("score_file"),
													   filename.c_str(),
													   getString("error"),
													   error.what());

			IO::messageBox(APP_NAME,
						   errorMessage,
						   IO::MessageBoxButtons::Ok,
						   IO::MessageBoxIcon::Error);
		}

		updateRecentFilesList(filename);
	}

	void ScoreEditor::loadMusic(const std::string filename)
	{
		Result result = context.audio.loadMusic(filename);
		if (result.isOk() || filename.empty())
		{
			context.workingData.musicFilename = filename;

			if (!context.workingData.filename.empty() && !context.isLoadingScore)
			{
				// We still want to let users know the music file changed, but hitpoints are no longer updated here
			}
		}
		else
		{
			std::string errorMessage = IO::formatString("%s\n\n%s: %s\n\n%s",
														getString("error_load_music_file"),
														getString("music_file"),
														filename.c_str(),
														result.getMessage().c_str());

			IO::messageBox(APP_NAME,
						   errorMessage,
						   IO::MessageBoxButtons::Ok,
						   IO::MessageBoxIcon::Error);
		}

		context.waveformL.generateMipChainsFromSampleBuffer(context.audio.musicBuffer, 0);
		context.waveformR.generateMipChainsFromSampleBuffer(context.audio.musicBuffer, 1);
		timeline.setPlaying(context, false);
		context.audio.setMusicOffset(context.getTimeAtCurrentTick(), context.workingData.musicOffset);
		timeline.calculateMaxOffsetFromScore(context.score);
	}

	void ScoreEditor::open()
	{
		IO::FileDialog fileDialog("Open Chart", Application::windowState.windowHandle);

		if (fileDialog.openFile() == IO::FileDialogResult::OK)
		{
			loadScore(fileDialog.outputFilename);
		}
	}

	bool ScoreEditor::trySave(const std::string filename)
	{
		if (filename.empty())
			return saveAs();
		else
			return save(filename);

		return false;
	}

	bool ScoreEditor::save(const std::string filename)
	{
		try
		{
			const auto laneExtension = context.score.metadata.laneExtension;
			context.score.metadata = context.workingData.toScoreMetadata();
			context.score.metadata.laneExtension = laneExtension;
			context.score.metadata.life = context.workingData.life;
			serializeScore(context.score, filename);
			UI::setWindowTitle(IO::File::getFilename(filename));
			context.upToDate = true;
		}
		catch (const std::exception &err)
		{
			IO::messageBox(APP_NAME,
						   IO::formatString("An error occurred while saving the score file\n%s", err.what()),
						   IO::MessageBoxButtons::Ok,
						   IO::MessageBoxIcon::Error);

			return false;
		}

		return true;
	}

	bool ScoreEditor::saveAs()
	{
		IO::FileDialog fileDialog("Save Chart", Application::windowState.windowHandle);
		fileDialog.inputFilename = IO::File::getFilenameWithoutExtension(context.workingData.filename);
		fileDialog.defaultExtension = AURORA_EXTENSION;

		if (fileDialog.saveFile() == IO::FileDialogResult::OK)
		{
			context.workingData.filename = fileDialog.outputFilename;
			const auto saved = save(context.workingData.filename);
			if (saved)
			{
				updateRecentFilesList(fileDialog.outputFilename);
			}

			return saved;
		}

		return false;
	}

	void ScoreEditor::drawMenubar()
	{
		ImGui::BeginMainMenuBar();
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10, 2));

		if (ImGui::BeginMenu(getString("file")))
		{
			if (ImGui::MenuItem(getString("new"), ToShortcutString(config.input.create)))
			{
				Application::windowState.resetting = true;
			}

			if (ImGui::MenuItem(getString("open"), ToShortcutString(config.input.open)))
			{
				Application::windowState.resetting = true;
				Application::windowState.shouldPickScore = true;
			}

			if (ImGui::BeginMenu(getString("open_recent")))
			{
				for (size_t index = 0; index < config.recentFiles.size(); index++)
				{
					const auto &scoreFile = config.recentFiles[index].first;
					if (ImGui::MenuItem(scoreFile.c_str()))
					{
						if (IO::File::exists(scoreFile))
						{
							Application::windowState.resetting = true;
							Application::pendingLoadScoreFile = scoreFile;
						}
						else
						{
							recentFileNotFoundDialog.removeFilename = scoreFile;
							recentFileNotFoundDialog.removeIndex = index;
							recentFileNotFoundDialog.open = true;
						}
					}
				}

				ImGui::Separator();
				if (ImGui::MenuItem(getString("clear"),
									nullptr,
									false,
									!config.recentFiles.empty()))
				{
					config.recentFiles.clear();
				}

				ImGui::EndMenu();
			}

			if (ImGui::MenuItem("Load from Sonolus..."))
			{
				sonolusImporter.openModal = true;
			}

			ImGui::Separator();
			if (ImGui::MenuItem(getString("save"), ToShortcutString(config.input.save)))
			{
				trySave(context.workingData.filename);
			}

			if (ImGui::MenuItem(getString("save_as"), ToShortcutString(config.input.saveAs)))
			{
				saveAs();
			}

			ImGui::Separator();
			if (ImGui::MenuItem(getString("exit"), ToShortcutString(ImGuiKey_F4, ImGuiMod_Alt)))
			{
				Application::windowState.closing = true;
			}

			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu(getString("edit")))
		{
			if (ImGui::MenuItem(getString("undo"), ToShortcutString(config.input.undo), false,
								context.history.hasUndo()))
				context.undo();

			if (ImGui::MenuItem(getString("redo"), ToShortcutString(config.input.redo), false,
								context.history.hasRedo()))
				context.redo();

			ImGui::Separator();
			if (ImGui::MenuItem(getString("delete"), ToShortcutString(config.input.deleteSelection),
								false, context.hasSelection()))
				context.deleteSelection(context.selectedNotes, context.selectedSpeedChanges, context.selectedTimeSkips, context.selectedHiders);

			if (ImGui::MenuItem(getString("cut"), ToShortcutString(config.input.cutSelection),
								false, context.hasSelection()))
				context.cutSelection();

			if (ImGui::MenuItem(getString("copy"), ToShortcutString(config.input.copySelection),
								false, context.hasSelection()))
				context.copySelection();

			if (ImGui::MenuItem(getString("copy_history"), "Ctrl+Shift+C"))
				copyHistoryWindow.open = true;

			if (ImGui::MenuItem(getString("paste"), ToShortcutString(config.input.paste)))
				context.paste(false);

			if (ImGui::MenuItem(getString("duplicate"), ToShortcutString(config.input.duplicate),
								false, context.hasSelection()))
				context.duplicateSelection(false);

			ImGui::Separator();
			if (ImGui::MenuItem(getString("select_all"), ToShortcutString(config.input.selectAll)))
				context.selectAll();

			ImGui::Separator();
			if (ImGui::MenuItem("Timing Editor..."))
			{
				timingEditorWindow.openForContext(context, timeline);
			}

			ImGui::Separator();
			if (ImGui::MenuItem(getString("settings"), ToShortcutString(config.input.openSettings)))
				settingsWindow.open = true;

			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu(getString("view")))
		{
			ImGui::MenuItem(getString("show_step_outlines"), NULL, &timeline.drawHoldStepOutlines);
			ImGui::MenuItem(getString("cursor_auto_scroll"), NULL, &config.followCursorInPlayback);
			ImGui::MenuItem(getString("return_to_last_tick"), NULL, &config.returnToLastSelectedTickOnPause);
			ImGui::MenuItem(getString("metronome"), NULL, &config.metronome);
			ImGui::MenuItem(getString("draw_waveform"), NULL, &config.drawWaveform);
			ImGui::MenuItem(getString("draw_hitboxes"), NULL, &timeline.drawHitBoxes);
			ImGui::MenuItem(getString("draw_note_overlap_glow"), NULL, &config.drawNoteOverlapWarnGlow);

			ImGui::EndMenu();
		}

		if (config.debugEnabled)
		{
			if (ImGui::BeginMenu(getString("debug")))
			{
#ifdef DEBUG
				ImGui::MenuItem("ImGui Demo Window", NULL, &showImGuiDemoWindow);
#endif

				if (ImGui::MenuItem("Auto Save"))
					autoSave();

				if (ImGui::MenuItem("Delete Old Auto Save (1)"))
					deleteOldAutoSave(1);

				if (ImGui::MenuItem("Delete Old Auto Save (Max)"))
					deleteOldAutoSave(config.autoSaveMaxCount);

				bool audioRunning = context.audio.isEngineStarted();
				if (ImGui::MenuItem(audioRunning ? "Stop Audio" : "Start Audio",
									audioRunning ? ICON_FA_VOLUME_UP : ICON_FA_VOLUME_MUTE))
				{
					if (audioRunning)
						context.audio.stopEngine();
					else
						context.audio.startEngine();
				}

				ImGui::EndMenu();
			}
		}

		if (ImGui::BeginMenu(getString("window")))
		{
			if (ImGui::MenuItem(getString("vsync"), NULL, &config.vsync))
				glfwSwapInterval(config.vsync);

			ImGui::MenuItem(getString("show_fps"), NULL, &config.showFPS);

			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu(getString("help")))
		{
			if (ImGui::MenuItem(getString("how_to_use"), ToShortcutString(config.input.openHelp)))
				help();

			if (ImGui::MenuItem(getString("about")))
				aboutDialog.open = true;

			ImGui::EndMenu();
		}

		if (config.showFPS)
		{
			std::string fps = IO::formatString("%.3fms (%.1fFPS)", ImGui::GetIO().DeltaTime * 1000,
											   ImGui::GetIO().Framerate);
			ImGui::SetCursorPosX(ImGui::GetWindowSize().x - ImGui::CalcTextSize(fps.c_str()).x -
								 ImGui::GetStyle().WindowPadding.x);
			ImGui::Text(fps.c_str());
		}

		ImGui::PopStyleVar();
		ImGui::EndMainMenuBar();
	}

	void ScoreEditor::drawToolbar()
	{
		ImGuiViewport * const viewport = ImGui::GetMainViewport();
		ImVec2 toolbarSize{viewport->WorkSize.x,
							UI::toolbarBtnSize.y + ImGui::GetStyle().WindowPadding.y + 5};

		// keep toolbar on top in main viewport
		ImGui::SetNextWindowViewport(viewport->ID);
		ImGui::SetNextWindowPos(viewport->WorkPos);
		ImGui::SetNextWindowSize(toolbarSize, ImGuiCond_Always);

		// toolbar style
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.f, 0.f, 0.f, 0.f});
		ImGui::PushStyleColor(ImGuiCol_Separator, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
		ImGui::Begin("##app_toolbar", NULL, ImGuiWindowFlags_Toolbar);

		if (UI::toolbarButton(ICON_FA_FILE,
							  getString("new"),
							  ToShortcutString(config.input.create)))
		{
			Application::windowState.resetting = true;
		}

		if (UI::toolbarButton(ICON_FA_FOLDER_OPEN,
							  getString("open"),
							  ToShortcutString(config.input.open)))
		{
			Application::windowState.resetting = true;
			Application::windowState.shouldPickScore = true;
		}

		if (UI::toolbarButton(ICON_FA_SAVE,
							  getString("save"),
							  ToShortcutString(config.input.save)))
			trySave(context.workingData.filename);

		UI::toolbarSeparator();

		if (UI::toolbarButton(ICON_FA_CUT,
							  getString("cut"),
							  ToShortcutString(config.input.cutSelection),
							  context.selectedNotes.size() > 0))
			context.cutSelection();

		if (UI::toolbarButton(ICON_FA_COPY,
							  getString("copy"),
							  ToShortcutString(config.input.copySelection),
							  context.selectedNotes.size() > 0))
			context.copySelection();

		if (UI::toolbarButton(ICON_FA_PASTE,
							  getString("paste"),
							  ToShortcutString(config.input.paste)))
			context.paste(false);

		if (UI::toolbarButton(ICON_FA_CLONE,
							  getString("duplicate"),
							  ToShortcutString(config.input.duplicate),
							  context.selectedNotes.size() > 0))
			context.duplicateSelection(false);

		UI::toolbarSeparator();

		if (UI::toolbarButton(ICON_FA_UNDO,
							  getString("undo"), ToShortcutString(config.input.undo),
							  context.history.hasUndo()))
			context.undo();

		if (UI::toolbarButton(ICON_FA_REDO,
							  getString("redo"), ToShortcutString(config.input.redo),
							  context.history.hasRedo()))
			context.redo();

		UI::toolbarSeparator();

		static constexpr TimelineMode visibleToolbarModes[] = {
			TimelineMode::Select,
			TimelineMode::InsertTap,
			TimelineMode::InsertHoldStart,
			TimelineMode::InsertHoldMid,
			TimelineMode::InsertSpeedChange,
			TimelineMode::InsertTimeSkip,
			TimelineMode::InsertHider,
			TimelineMode::InsertConnectorHider,
			TimelineMode::InsertBPM,
			TimelineMode::InsertTimeSign
		};

		for (int idx = 0; idx < arrayLength(visibleToolbarModes); ++idx)
		{
			int i = (int)visibleToolbarModes[idx];
			std::string img{IO::concat("toolbar", timelineModes[i], "_")};
			if (i == (int)TimelineMode::InsertHider)
			{
				img = "toolbar_note_hider";
			}
			else if (i == (int)TimelineMode::InsertConnectorHider)
			{
				img = "toolbar_hider";
			}
			else if (i == (int)TimelineMode::InsertHoldMid)
			{
				img.append("_").append(TOOLBAR_HOLD_STEP_NAMES[(int)edit.stepType]);
			}

			const MultiInputBinding *binding = (i < arrayLength(timelineModeBindings)) ? timelineModeBindings[i] : nullptr;
			const char *shortcut = binding ? ToShortcutString(*binding) : "";

			if (UI::toolbarImageButton(img.c_str(),
									   getString(timelineModes[i]),
									   shortcut,
									   true,
									   (int)timeline.getMode() == i))
			{
				timeline.changeMode((TimelineMode)i);
			}
		}

		ImGui::PopStyleColor(3);
		ImGui::PopStyleVar(2);
		ImGui::End();
	}

	void ScoreEditor::help()
	{
		std::string path = Application::getAppDir() + "readme.html";
#ifdef _WIN32
		std::wstring wPath = IO::mbToWideStr(path);
		ShellExecuteW(0, 0, wPath.c_str(), 0, 0, SW_SHOW);
#elif __APPLE__
		std::string cmd = "open \"" + path + "\"";
		system(cmd.c_str());
#else
		std::string cmd = "xdg-open \"" + path + "\"";
		system(cmd.c_str());
#endif
	}

	void ScoreEditor::loadPresets(const std::string path)
	{
		presetManager.loadPresets(path);
	}

	void ScoreEditor::savePresets(const std::string path)
	{
		presetManager.savePresets(path);
	}

	void ScoreEditor::autoSave()
	{
		if (context.workingData.filename.empty())
			return;

		int laneExtension = context.score.metadata.laneExtension;
		context.score.metadata = context.workingData.toScoreMetadata();
		context.score.metadata.laneExtension = laneExtension;

		std::filesystem::path p(stripAutosaveSuffix(context.workingData.filename));
		std::filesystem::path parent = p.parent_path();
		std::string stem = p.stem().string();
		std::string ext = p.extension().string();
		if (ext.empty()) ext = AURORA_EXTENSION;
		std::string targetPath = (parent / (stem + "_autosave" + ext)).string();

		serializeScore(context.score, targetPath);
	}

	int ScoreEditor::deleteOldAutoSave(const int count) const
	{
		return 0;
	}
}
