#include "IconsFontAwesome5.h"
#include "ImGui/imgui.h"
#include "ImGui/imgui_stdlib.h"

#include "Application.h"
#include "ApplicationConfiguration.h"
#include "Constants.h"
#include "File.h"
#include "NoteTypes.h"
#include "ScoreContext.h"
#include "ScoreEditorWindows.h"
#include "ResourceManager.h"
#include "UI.h"
#include "Utilities.h"
#include "Tempo.h"

namespace MikuMikuWorld
{
	void ScorePropertiesWindow::update(ScoreContext &context)
	{
		if (ImGui::CollapsingHeader(IO::concat(ICON_FA_ALIGN_LEFT, getString("metadata"), " ").c_str(),
									ImGuiTreeNodeFlags_DefaultOpen))
		{
			UI::beginPropertyColumns("metadata");

			UI::propertyLabel(getString("life"));

			auto life = context.workingData.life;
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - UI::btnSmall.x - ImGui::GetStyle().ItemSpacing.x);
			int step = 1;
			bool lifeEdited = ImGui::InputScalar("##life_prop", ImGuiDataType_S32, &life, &step, &step, "%d");

			ImGui::SameLine();
			ImGui::PushID("recalc_life");
			bool recalcClicked = ImGui::Button(ICON_FA_REDO, UI::btnSmall);
			ImGui::PopID();
			if (recalcClicked)
			{
				float songDurationInMinutes = 0.0f;
				const auto [lowestNote, highestNote] = std::ranges::minmax_element(context.score.notes, {}, [](const auto &note) { return note.second.tick; });
				if (highestNote != context.score.notes.end())
				{
					const float maxSeconds = accumulateDuration(highestNote->second.tick, TICKS_PER_BEAT, context.score.tempoChanges);
					songDurationInMinutes = maxSeconds / 60.0f;
				}

				if (songDurationInMinutes > 0.0f)
				{
					const float realNpm = context.scoreStats.combo / songDurationInMinutes;
					const float threshold = config.health_npm_threshold > 0.0f ? config.health_npm_threshold : 60.0f;
					life = std::ceil((config.base_health_per_minute + (realNpm / threshold)) * songDurationInMinutes);
					lifeEdited = true;
				}
			}
			UI::tooltip(getString("recalculate_hitpoints"));

			if (lifeEdited)
			{
				life = std::clamp(life, 0, 1000);
				Score prev = context.score;
				context.workingData.life = life;
				context.pushHistory("Change hitpoints", prev, context.score);
			}

			ImGui::NextColumn();
			UI::endPropertyColumns();
		}

		if (ImGui::CollapsingHeader(IO::concat(ICON_FA_VOLUME_UP, getString("audio"), " ").c_str(),
									ImGuiTreeNodeFlags_DefaultOpen))
		{
			UI::beginPropertyColumns("audio");

			auto musicFileName = context.workingData.musicFilename;
			const auto filePickResult = UI::addFileProperty(getString("music_file"), musicFileName);
			if (filePickResult == 1 && musicFileName != context.workingData.musicFilename)
			{
				isPendingLoadMusic = true;
				pendingLoadMusicFilename = musicFileName;
				context.workingData.musicFilename = pendingLoadMusicFilename;
			}
			else if (filePickResult == 2)
			{
				IO::FileDialog fileDialog("Open Audio File", Application::windowState.windowHandle);

				if (fileDialog.openFile() == IO::FileDialogResult::OK)
				{
					pendingLoadMusicFilename = fileDialog.outputFilename;
					isPendingLoadMusic = true;
					context.workingData.musicFilename = pendingLoadMusicFilename;
				}
			}

			auto offset = context.workingData.musicOffset;
			UI::addDragFloatProperty(getString("music_offset"), offset, "%.3fms");
			if (offset != context.workingData.musicOffset)
			{
				context.workingData.musicOffset = offset;
				context.audio.setMusicOffset(context.getTimeAtCurrentTick(), offset);
			}

			// volume controls
			auto master = context.audio.getMasterVolume();
			auto bgm = context.audio.getMusicVolume();
			auto se = context.audio.getSoundEffectsVolume();
			auto metronomeVol = context.audio.getMetronomeVolume();

			UI::addPercentSliderProperty(getString("volume_master"), master);
			UI::addPercentSliderProperty(getString("volume_bgm"), bgm);
			UI::addPercentSliderProperty(getString("volume_se"), se);
			UI::addPercentSliderProperty(getString("volume_metronome"), metronomeVol);

			UI::endPropertyColumns();

			if (master != context.audio.getMasterVolume())
			{
				context.audio.setMasterVolume(master);
			}

			if (bgm != context.audio.getMusicVolume())
			{
				context.audio.setMusicVolume(bgm);
			}

			if (se != context.audio.getSoundEffectsVolume())
			{
				context.audio.setSoundEffectsVolume(se);
			}

			if (metronomeVol != context.audio.getMetronomeVolume())
			{
				context.audio.setMetronomeVolume(metronomeVol);
				config.metronomeVolume = metronomeVol;
			}
		}

		if (ImGui::CollapsingHeader(IO::concat(ICON_FA_CHART_BAR, getString("statistics"), " ").c_str(),
									ImGuiTreeNodeFlags_DefaultOpen))
		{
			if (ImGui::BeginTable("statistics", 4, ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp))
			{
				ImGui::TableSetupColumn("Notes type");
				ImGui::TableSetupColumn("Total");
				ImGui::TableSetupColumn("Current segment");
				ImGui::TableSetupColumn("Up to cursor");
				ImGui::TableHeadersRow();

				if (config.statsShowTaps)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("taps"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.taps);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.taps_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.taps_from_start);
				}

				if (config.statsShowFlicks)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("flicks"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.flicks);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.flicks_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.flicks_from_start);
				}

				if (config.statsShowHolds)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("holds"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.holds);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.holds_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.holds_from_start);
				}

				if (config.statsShowHoldTicks)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("steps"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.ticks);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.ticks_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.ticks_from_start);
				}

				if (config.statsShowModifiers)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("speed_changes"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.speed_changes);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.speed_changes_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.speed_changes_from_start);
				}

				if (config.statsShowSpeedChanges)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("speed_changes_only"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.speed_changes_only);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.speed_changes_only_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.speed_changes_only_from_start);
				}

				if (config.statsShowTimeSkips)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("time_skips"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.time_skips);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.time_skips_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.time_skips_from_start);
				}

				if (config.statsShowNoteHiders)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("note_hiders"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.note_hiders);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.note_hiders_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.note_hiders_from_start);
				}

				if (config.statsShowConnectorHiders)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("connector_hiders"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.connector_hiders);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.connector_hiders_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.connector_hiders_from_start);
				}

				if (config.statsShowSublayers)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("sublayers"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.sublayers);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.sublayers_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.sublayers_from_start);
				}

				if (config.statsShowHiddenNotes)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("hidden_notes"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.hidden_notes);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.hidden_notes_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.hidden_notes_from_start);
				}

				if (config.statsShowTotal)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("total"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.total);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.total_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.total_from_start);
				}

				if (config.statsShowCombo)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("combo"));
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.combo);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.combo_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%d", context.scoreStats.combo_from_start);
				}

				if (config.statsShowNpm)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("notes_per_minute"));
					ImGui::TableNextColumn();
					ImGui::Text("%.0f", context.scoreStats.npm);
					ImGui::TableNextColumn();
					ImGui::Text("%.0f", context.scoreStats.npm_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%.0f", context.scoreStats.npm_from_start);
				}

				if (config.statsShowNps)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("notes_per_second"));
					ImGui::TableNextColumn();
					ImGui::Text("%.2f", context.scoreStats.npm / 60.0f);
					ImGui::TableNextColumn();
					ImGui::Text("%.2f", context.scoreStats.npm_in_segment / 60.0f);
					ImGui::TableNextColumn();
					ImGui::Text("%.2f", context.scoreStats.npm_from_start / 60.0f);
				}

				if (config.statsShowAvgDiff)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("average_difficulty"));
					ImGui::TableNextColumn();
					ImGui::Text("%.1f", context.scoreStats.avg_diff);
					ImGui::TableNextColumn();
					ImGui::Text("%.1f", context.scoreStats.avg_diff_in_segment);
					ImGui::TableNextColumn();
					ImGui::Text("%.1f", context.scoreStats.avg_diff_from_start);
				}

				if (config.statsShowHardestSegment)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("hardest_segment"));
					ImGui::TableNextColumn();
					ImGui::Text("%.1f", context.scoreStats.hardest_segm);
					ImGui::TableNextColumn();
					ImGui::Text("");
					ImGui::TableNextColumn();
					ImGui::Text("");
				}

				if (config.statsShowEasiestSegment)
				{
					ImGui::TableNextColumn();
					ImGui::Text(getString("easiest_segment"));
					ImGui::TableNextColumn();
					ImGui::Text("%.1f", context.scoreStats.easiest_segm);
					ImGui::TableNextColumn();
					ImGui::Text("");
					ImGui::TableNextColumn();
					ImGui::Text("");
				}

				ImGui::EndTable();
			}
		}
	}

	void ScoreNotePropertiesWindow::update(ScoreContext &context)
	{
		if (!context.selectedNotes.size() && !context.selectedSpeedChanges.size() && !context.selectedTimeSkips.size() && !context.selectedHiders.size())
		{
			ImGui::Text("%s", getString("note_properties_not_selected"));
			return;
		}

		Score prev = context.score;
		bool edited = false;

		int selectedTick = 0;
		int selectedLayer = 0;
		float selectedLane = 0.f;
		if (context.selectedNotes.size() >= 1)
		{
			const auto it = context.score.notes.find(*context.selectedNotes.begin());
			if (it == context.score.notes.end())
			{
				ImGui::Text("%s", getString("note_properties_not_selected"));
				return;
			}
			selectedTick = it->second.tick;
			selectedLayer = it->second.layer_id;
			selectedLane = it->second.lane;
		}
		else if (context.selectedSpeedChanges.size() >= 1)
		{
			const auto it = context.score.speedChanges.find(*context.selectedSpeedChanges.begin());
			if (it == context.score.speedChanges.end())
			{
				ImGui::Text("%s", getString("note_properties_not_selected"));
				return;
			}
			selectedTick = it->second.tick;
			selectedLayer = it->second.layer_id;
			selectedLane = it->second.lane;
		}
		else if (context.selectedTimeSkips.size() >= 1)
		{
			const auto it = context.score.timeSkips.find(*context.selectedTimeSkips.begin());
			if (it == context.score.timeSkips.end())
			{
				ImGui::Text("%s", getString("note_properties_not_selected"));
				return;
			}
			selectedTick = it->second.tick;
			selectedLayer = it->second.layer_id;
			selectedLane = it->second.lane;
		}
		else if (context.selectedHiders.size() >= 1)
		{
			const auto it = context.score.hiders.find(*context.selectedHiders.begin());
			if (it == context.score.hiders.end())
			{
				ImGui::Text("%s", getString("note_properties_not_selected"));
				return;
			}
			selectedTick = it->second.tick;
			selectedLayer = it->second.layer_id;
			selectedLane = it->second.lane;
		}
		else
		{
			ImGui::Text("%s", getString("note_properties_not_selected"));
			return;
		}

		if (ImGui::CollapsingHeader(IO::concat(ICON_FA_COG, getString("general"), " ").c_str(),
									ImGuiTreeNodeFlags_DefaultOpen))
		{
			UI::beginPropertyColumns("general");

			double beat = selectedTick / static_cast<double>(TICKS_PER_BEAT);
			if (UI::addDoubleProperty(getString("beat"), beat, "%.3f"))
			{
				const int newTick = static_cast<int>(std::llround(beat * static_cast<double>(TICKS_PER_BEAT)));
				for (auto &id : context.selectedNotes)
				{
					const auto it = context.score.notes.find(id);
					if (it != context.score.notes.end())
						it->second.tick = newTick;
				}
				for (auto &id : context.selectedSpeedChanges)
				{
					const auto it = context.score.speedChanges.find(id);
					if (it != context.score.speedChanges.end())
						it->second.tick = newTick;
				}
				for (auto &id : context.selectedTimeSkips)
				{
					const auto tsIt = context.score.timeSkips.find(id);
					if (tsIt != context.score.timeSkips.end())
						tsIt->second.tick = newTick;
				}
				for (auto &id : context.selectedHiders)
				{
					const auto hIt = context.score.hiders.find(id);
					if (hIt != context.score.hiders.end())
						hIt->second.tick = newTick;
				}
				edited = true;
			}

			if (config.showTickInProperties)
			{
				if (UI::addIntProperty(getString("tick"), selectedTick))
				{
					for (const auto &id : context.selectedNotes)
					{
						const auto it = context.score.notes.find(id);
						if (it != context.score.notes.end())
							it->second.tick = selectedTick;
					}
					for (const auto &id : context.selectedSpeedChanges)
					{
						const auto it = context.score.speedChanges.find(id);
						if (it != context.score.speedChanges.end())
							it->second.tick = selectedTick;
					}
					for (const auto &id : context.selectedTimeSkips)
					{
						const auto tsIt = context.score.timeSkips.find(id);
						if (tsIt != context.score.timeSkips.end())
							tsIt->second.tick = selectedTick;
					}
					for (const auto &id : context.selectedHiders)
					{
						const auto hIt = context.score.hiders.find(id);
						if (hIt != context.score.hiders.end())
							hIt->second.tick = selectedTick;
					}
					edited = true;
				}
			}

			UI::propertyLabel(getString("layer"));
			const std::string layer_name = context.score.layers[selectedLayer].layer_name;
			if (ImGui::BeginCombo(IO::concat("##", getString("layer")).c_str(), layer_name.c_str()))
			{
				for (int i = 0; i < context.score.layers.size(); i++)
				{
					const auto &layer = context.score.layers[i];
					bool selected = selectedLayer == i;
					if (ImGui::Selectable(layer.layer_name.c_str(), selected))
					{
						context.setLayer(i);
					}
				}
				ImGui::EndCombo();
			}
			ImGui::NextColumn();

			const float minL = MIN_LANE - 2 - context.score.metadata.laneExtension;
			const float maxL = MAX_LANE + 2 + context.score.metadata.laneExtension;

			auto displayLaneMin = (minL - NUM_LANES / 2) / 2.f;
			auto displayLaneMax = (maxL - NUM_LANES / 2) / 2.f;
			auto displayLane = std::clamp((selectedLane - NUM_LANES / 2) / 2.f, displayLaneMin, displayLaneMax);
			if (UI::addFloatProperty(getString("lane"), displayLane, "%.2f", displayLaneMin, displayLaneMax, .5f, 1.f))
			{
				float newLane = 2 * displayLane + NUM_LANES / 2;
				for (const auto &id : context.selectedNotes)
				{
					const auto it = context.score.notes.find(id);
					if (it != context.score.notes.end())
						it->second.lane = std::clamp(newLane, minL, maxL - it->second.width + 1.f);
				}
				for (const auto &id : context.selectedSpeedChanges)
				{
					const auto it = context.score.speedChanges.find(id);
					if (it != context.score.speedChanges.end())
						it->second.lane = std::clamp(newLane, minL, maxL - it->second.width + 1.f);
				}
				for (const auto &id : context.selectedTimeSkips)
				{
					const auto it = context.score.timeSkips.find(id);
					if (it != context.score.timeSkips.end())
						it->second.lane = std::clamp(newLane, minL, maxL - it->second.width + 1.f);
				}
				for (const auto &id : context.selectedHiders)
				{
					const auto it = context.score.hiders.find(id);
					if (it != context.score.hiders.end())
						it->second.lane = std::clamp(newLane, minL, maxL - it->second.width + 1.f);
				}
				edited = true;
			}

			UI::endPropertyColumns();
		}

		if (context.selectedNotes.size())
		{
			ImGui::PushID("notes");
			bool multipleHold = false;
			int holdIndex = -1;
			for (int id : context.selectedNotes)
			{
				const Note &n = context.score.notes.at(id);
				if (n.isHold(context.score.holdNotes))
				{
					auto prevHoldIndex = holdIndex;
					if (n.isHoldStart(context.score.holdNotes))
					{
						holdIndex = id;
					}
					else
					{
						holdIndex = n.parentID;
					}

					if (prevHoldIndex != -1 &&
						prevHoldIndex != holdIndex)
					{
						multipleHold = true;
						break;
					}
				}
			}

			bool foundNote = false;
			Note tempNote;
			const auto firstNoteIt = context.score.notes.find(*context.selectedNotes.begin());
			if (firstNoteIt != context.score.notes.end())
			{
				tempNote = firstNoteIt->second;
				foundNote = true;
			}

			if (foundNote)
			{
				Note &note = firstNoteIt->second;
				if (ImGui::CollapsingHeader(
					IO::concat(ICON_FA_COG, getString("note_properties_note"), " ").c_str(),
					ImGuiTreeNodeFlags_DefaultOpen))
				{
					UI::beginPropertyColumns("note_properties_note");

			if (context.hasHoldInSelection() &&
				!multipleHold &&
				note.getStepType() != HoldStepType::Hidden ||
				!note.isHold(context.score.holdNotes))
			{
				// Display the flick type choice for all hold note elements but the hidden
				if (UI::addFlickSelectPropertyWithNone(getString("flick"),
													   note.flick,
													   flickTypes,
													   arrayLength(flickTypes)))
				{
					if (!note.isHold(context.score.holdNotes))
					{
						note.setType(note.flick == FlickType::Left ? NoteType::FlickLeft :
									 note.flick == FlickType::Right ? NoteType::FlickRight :
									 note.flick == FlickType::Up ? NoteType::FlickUp :
									 note.flick == FlickType::Down ? NoteType::FlickDown :
									 NoteType::Tap
						);
					}
					else
					{
						const auto &hold = context.score.holdNotes.at(holdIndex);

						note.setType(note.flick == FlickType::Left ? NoteType::FlickLeft :
									 note.flick == FlickType::Right ? NoteType::FlickRight :
									 note.flick == FlickType::Up ? NoteType::FlickUp :
									 note.flick == FlickType::Down ? NoteType::FlickDown :
									 note.ID == hold.hold_start.ID ? NoteType::HoldStart :
									 note.ID == hold.hold_end.ID ? NoteType::HoldEnd :
									 NoteType::HoldMid);

						// Update the early window shorten type when necessary
						if (note.flick == FlickType::None &&
							(note.isHoldMid(context.score.holdNotes) ||
							 note.isHoldEnd(context.score.holdNotes)) &&
							note.earlyWindowShortenType == ShortenToWindowType::Good)
						{
							note.earlyWindowShortenType = ShortenToWindowType::None;
						}
					}

					for (const auto noteID : context.selectedNotes)
					{
						auto &note = context.score.notes.at(noteID);
						if (!note.isHold(context.score.holdNotes))
						{
							note.flick = note.flick;
						}
					}

					context.scoreStats.calculateStats(context.score, context.cursorTick);
				}
			}

			if (note.getStepType() != HoldStepType::Hidden)
			{
				auto valueChanged = false;
				if ((note.isHoldMid(context.score.holdNotes) ||
					 note.isHoldEnd(context.score.holdNotes)) && !note.isFlick())
				{
					valueChanged = UI::addSelectProperty(getString("shorten_early_window"),
														 note.earlyWindowShortenType,
														 noGoodShortenWindowTypes,
														 arrayLength(noGoodShortenWindowTypes));
				}
				else
				{
					valueChanged = UI::addSelectProperty(getString("shorten_early_window"),
														 note.earlyWindowShortenType,
														 shortenWindowTypes,
														 arrayLength(shortenWindowTypes));
				}
				if (valueChanged)
				{
					for (const auto id : context.selectedNotes)
					{
						context.score.notes.at(id).earlyWindowShortenType = note.earlyWindowShortenType;
					}
					edited = true;
				}
			}

			if (note.getStepType() != HoldStepType::Hidden)
			{
				auto sfxChanged = UI::addSelectProperty("Sound Effect",
														 note.customSoundEffect,
														 customSoundEffects,
														 arrayLength(customSoundEffects));
				if (sfxChanged)
				{
					for (const auto id : context.selectedNotes)
					{
						auto &n = context.score.notes.at(id);
						if (n.getStepType() != HoldStepType::Hidden)
						{
							n.customSoundEffect = note.customSoundEffect;
						}
					}
					edited = true;
				}
			}

			bool invertedSimline = !note.hasLine;
			if (UI::addCheckboxProperty(getString("inverted_simline_behaviour"), invertedSimline))
			{
				for (const auto id : context.selectedNotes)
				{
					context.score.notes.at(id).hasLine = !invertedSimline;
				}
				edited = true;
			}

			if (note.parentID != -1)
			{
				auto connSfxChanged = UI::addSelectProperty("Connector SFX",
														 note.connectorSfx,
														 customSoundEffects,
														 arrayLength(customSoundEffects));
				if (connSfxChanged)
				{
					for (const auto id : context.selectedNotes)
					{
						auto &n = context.score.notes.at(id);
						if (n.parentID != -1)
						{
							n.connectorSfx = note.connectorSfx;
						}
					}
					edited = true;
				}
			}
			
			const char* markerTypes[] = {"None", "Mistake", "Question", "Info"};
			auto markerChanged = UI::addSelectProperty(getString("note_marker"),
													   note.marker,
													   markerTypes,
													   arrayLength(markerTypes));
			if (markerChanged)
			{
				for (const auto id : context.selectedNotes)
				{
					context.score.notes.at(id).marker = note.marker;
					if (note.marker == 0)
					{
						context.score.notes.at(id).comment = "";
					}
				}
				edited = true;
			}
			if (note.marker > 0)
			{
				UI::propertyLabel(getString("note_comment"));
				char commentBuffer[2048];
				strcpy_s(commentBuffer, sizeof(commentBuffer), note.comment.c_str());
				if (ImGui::InputTextMultiline(UI::labelID("note_comment"), commentBuffer, sizeof(commentBuffer), ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4), ImGuiInputTextFlags_WordWrap))
				{
					for (const auto id : context.selectedNotes)
					{
						context.score.notes.at(id).comment = commentBuffer;
					}
					edited = true;
				}
				ImGui::NextColumn();
			}

			UI::endPropertyColumns();
			}


			if (context.hasHoldInSelection())
			{
				if (ImGui::CollapsingHeader(IO::concat(ICON_FA_COG,
													   getString("note_properties_hold_note"),
													   " ").c_str(),
											ImGuiTreeNodeFlags_DefaultOpen))
				{
					if (multipleHold)
					{
						ImGui::Text("%s", getString("note_properties_many_hold_notes"));
					}
					else
					{
						auto &hold = context.score.holdNotes.at(holdIndex);

						UI::beginPropertyColumns("note_properties_hold_note");

						bool hasStepType = false;
						Note stepTypeNote;
						for (auto id : context.selectedNotes)
						{
							auto &n = context.score.notes.at(id);
							if (n.isHold(context.score.holdNotes))
							{
								if (!hasStepType)
								{
									stepTypeNote = n;
								}
								hasStepType = true;
							}
						}

						if (hasStepType)
						{
							auto stepType = stepTypeNote.ID == hold.hold_start.ID ? hold.hold_start.step_type : stepTypeNote.ID == hold.hold_end.ID ? hold.hold_end.step_type : hold.steps.at(hold.getHoldStepIndex(stepTypeNote.ID)).step_type;
							auto valueChanged = false;
							if (stepTypeNote.ID == hold.hold_start.ID ||
								stepTypeNote.ID == hold.hold_end.ID)
							{
								valueChanged = UI::addSelectProperty(getString("hold_type"),
																	 stepType,
																	 holdEdgeStepTypes,
																	 arrayLength(holdEdgeStepTypes));
							}
							else
							{
								valueChanged = UI::addSelectProperty(getString("hold_type"),
																	 stepType,
																	 holdMidStepTypes,
																	 arrayLength(holdMidStepTypes));
							}
							if (valueChanged)
							{
								for (const auto id : context.selectedNotes)
								{
									auto &note = context.score.notes.at(id);
									note.setStepType(stepType);
									if (stepType == HoldStepType::Hidden)
									{
										note.customSoundEffect = CustomSoundEffect::Default;
										note.earlyWindowShortenType = ShortenToWindowType::None;
									}

									if (note.isHold(context.score.holdNotes))
									{
										if (note.ID == hold.hold_start.ID)
										{
											hold.hold_start.step_type = stepType;
											if (stepType == HoldStepType::Hidden && note.isFlick())
											{
												note.setType(NoteType::HoldStart);
											}
										}
										else if (note.ID == hold.hold_end.ID)
										{
											hold.hold_end.step_type = stepType;
											if (stepType == HoldStepType::Hidden && note.isFlick())
											{
												note.setType(NoteType::HoldEnd);
											}
										}
										else
										{
											int stepIdx = hold.getHoldStepIndex(note.ID);
											if (stepIdx >= 0 && stepIdx < static_cast<int>(hold.steps.size()))
											{
												hold.steps[stepIdx].step_type = stepType;
											}
											if (stepType == HoldStepType::Hidden && note.isFlick())
											{
												note.setType(NoteType::HoldMid);
											}
										}
									}
								}

								context.scoreStats.calculateStats(context.score, context.cursorTick);

								edited = true;
							}
						} // hasStepType
					} // Single hold selected
				} // Hold note properties

				UI::endPropertyColumns();
			} // Hold selected
			} // foundNote
			ImGui::PopID();
		} // Notes selected

		if (context.selectedSpeedChanges.size())
		{
			ImGui::PushID("speed_changes");
			const auto firstScIt = context.score.speedChanges.find(*context.selectedSpeedChanges.begin());
			if (firstScIt == context.score.speedChanges.end())
			{
				ImGui::PopID();
				return;
			}
			SpeedChange &speedChange = firstScIt->second;
			if (ImGui::CollapsingHeader(
				IO::concat(ICON_FA_FAST_FORWARD, getString("note_properties_speed_change"), " ")
				.c_str(),
				ImGuiTreeNodeFlags_DefaultOpen))
			{
				UI::beginPropertyColumns("note_properties_speed_change");

				if (UI::addFloatProperty(getString("speed_change"), speedChange.speed, "%.3f"))
				{
					for (auto id : context.selectedSpeedChanges)
					{
						const auto it = context.score.speedChanges.find(id);
						if (it != context.score.speedChanges.end())
							it->second.speed = speedChange.speed;
					}
					edited = true;
				}

				if (UI::addCheckboxProperty(getString("interpolation"), speedChange.interpolation))
				{
					for (auto id : context.selectedSpeedChanges)
					{
						const auto it = context.score.speedChanges.find(id);
						if (it != context.score.speedChanges.end())
							it->second.interpolation = speedChange.interpolation;
					}
					edited = true;
				}

				if (UI::addCheckboxProperty(getString("speed_addition"), speedChange.speedAddition))
				{
					for (auto id : context.selectedSpeedChanges)
					{
						const auto it = context.score.speedChanges.find(id);
						if (it != context.score.speedChanges.end())
							it->second.speedAddition = speedChange.speedAddition;
					}
					edited = true;
				}

				const char* markerTypes[] = {"None", "Mistake", "Question", "Info"};
				auto markerChanged = UI::addSelectProperty(getString("note_marker"),
														   speedChange.marker,
														   markerTypes,
														   arrayLength(markerTypes));
				if (markerChanged)
				{
					for (const auto id : context.selectedSpeedChanges)
					{
						const auto it = context.score.speedChanges.find(id);
						if (it == context.score.speedChanges.end()) continue;
						it->second.marker = speedChange.marker;
						if (speedChange.marker == 0)
						{
							it->second.comment = "";
						}
					}
					edited = true;
				}
				if (speedChange.marker > 0)
				{
					UI::propertyLabel(getString("note_comment"));
					char commentBuffer[2048];
					strcpy_s(commentBuffer, sizeof(commentBuffer), speedChange.comment.c_str());
					if (ImGui::InputTextMultiline(UI::labelID("note_comment"), commentBuffer, sizeof(commentBuffer), ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4), ImGuiInputTextFlags_WordWrap))
					{
						for (const auto id : context.selectedSpeedChanges)
						{
							const auto it = context.score.speedChanges.find(id);
							if (it != context.score.speedChanges.end())
								it->second.comment = commentBuffer;
						}
						edited = true;
					}
					ImGui::NextColumn();
				}

				UI::endPropertyColumns();
			}
			ImGui::PopID();
		}

		if (context.selectedTimeSkips.size())
		{
			ImGui::PushID("time_skips");
			const auto firstTsIt = context.score.timeSkips.find(*context.selectedTimeSkips.begin());
			if (firstTsIt == context.score.timeSkips.end())
			{
				ImGui::PopID();
				return;
			}
			TimeSkip &timeSkip = firstTsIt->second;
			if (ImGui::CollapsingHeader(
				IO::concat(ICON_FA_STEP_FORWARD, getString("time_skip_value"), " ")
				.c_str(),
				ImGuiTreeNodeFlags_DefaultOpen))
			{
				UI::beginPropertyColumns("note_properties_time_skip");

				if (UI::addFloatProperty(getString("time_skip_value"), timeSkip.skip, "%.3f"))
				{
					for (auto id : context.selectedTimeSkips)
					{
						const auto it = context.score.timeSkips.find(id);
						if (it != context.score.timeSkips.end())
							it->second.skip = timeSkip.skip;
					}
					edited = true;
				}

				UI::endPropertyColumns();
				UI::beginPropertyColumns("note_properties_time_skip_speed_product");

				if (UI::addCheckboxProperty(getString("speed_product"), timeSkip.speedProduct))
				{
					for (auto id : context.selectedTimeSkips)
					{
						const auto it = context.score.timeSkips.find(id);
						if (it != context.score.timeSkips.end())
							it->second.speedProduct = timeSkip.speedProduct;
					}
					edited = true;
				}

				if (UI::addCheckboxProperty(getString("late"), timeSkip.late))
				{
					for (auto id : context.selectedTimeSkips)
					{
						const auto it = context.score.timeSkips.find(id);
						if (it != context.score.timeSkips.end())
							it->second.late = timeSkip.late;
					}
					edited = true;
				}

				const char* markerTypes[] = {"None", "Mistake", "Question", "Info"};
				auto markerChanged = UI::addSelectProperty(getString("note_marker"),
														   timeSkip.marker,
														   markerTypes,
														   arrayLength(markerTypes));
				if (markerChanged)
				{
					for (const auto id : context.selectedTimeSkips)
					{
						const auto it = context.score.timeSkips.find(id);
						if (it == context.score.timeSkips.end()) continue;
						it->second.marker = timeSkip.marker;
						if (timeSkip.marker == 0)
						{
							it->second.comment = "";
						}
					}
					edited = true;
				}
				if (timeSkip.marker > 0)
				{
					UI::propertyLabel(getString("note_comment"));
					char commentBuffer[2048];
					strcpy_s(commentBuffer, sizeof(commentBuffer), timeSkip.comment.c_str());
					if (ImGui::InputTextMultiline(UI::labelID("note_comment"), commentBuffer, sizeof(commentBuffer), ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4), ImGuiInputTextFlags_WordWrap))
					{
						for (const auto id : context.selectedTimeSkips)
						{
							const auto it = context.score.timeSkips.find(id);
							if (it != context.score.timeSkips.end())
								it->second.comment = commentBuffer;
						}
						edited = true;
					}
					ImGui::NextColumn();
				}

				UI::endPropertyColumns();
			}
			ImGui::PopID();
		}

		if (context.selectedHiders.size())
		{
			ImGui::PushID("hiders");
			const auto firstHIt = context.score.hiders.find(*context.selectedHiders.begin());
			if (firstHIt == context.score.hiders.end())
			{
				ImGui::PopID();
				return;
			}
			Hider &hider = firstHIt->second;
			if (ImGui::CollapsingHeader(
				IO::concat(ICON_FA_EYE_SLASH, getString("hider"), " ").c_str(),
				ImGuiTreeNodeFlags_DefaultOpen))
			{
				UI::beginPropertyColumns("note_properties_hider");

				const int minOp = -100;
				if (UI::addIntProperty(getString("opacity"), hider.opacity, "%d", minOp, 100))
				{
					for (auto id : context.selectedHiders)
					{
						const auto it = context.score.hiders.find(id);
						if (it != context.score.hiders.end())
						{
							it->second.opacity = std::clamp(hider.opacity, -100, 100);
						}
					}
					edited = true;
				}

				if (UI::addCheckboxProperty(getString("interpolation"), hider.interpolation))
				{
					for (auto id : context.selectedHiders)
					{
						const auto it = context.score.hiders.find(id);
						if (it != context.score.hiders.end())
							it->second.interpolation = hider.interpolation;
					}
					edited = true;
				}

				if (UI::addCheckboxProperty(getString("opacity_multiplication"), hider.opacityMultiplication))
				{
					for (auto id : context.selectedHiders)
					{
						const auto it = context.score.hiders.find(id);
						if (it != context.score.hiders.end())
							it->second.opacityMultiplication = hider.opacityMultiplication;
					}
					edited = true;
				}

				UI::endPropertyColumns();
				UI::beginPropertyColumns("note_properties_hider_comment");

				const char* markerTypes[] = {"None", "Mistake", "Question", "Info"};
				auto markerChanged = UI::addSelectProperty(getString("note_marker"),
														   hider.marker,
														   markerTypes,
														   arrayLength(markerTypes));
				if (markerChanged)
				{
					for (const auto id : context.selectedHiders)
					{
						const auto it = context.score.hiders.find(id);
						if (it == context.score.hiders.end()) continue;
						it->second.marker = hider.marker;
						if (hider.marker == 0)
						{
							it->second.comment = "";
						}
					}
					edited = true;
				}
				if (hider.marker > 0)
				{
					UI::propertyLabel(getString("note_comment"));
					char commentBuffer[2048];
					strcpy_s(commentBuffer, sizeof(commentBuffer), hider.comment.c_str());
					if (ImGui::InputTextMultiline(UI::labelID("note_comment"), commentBuffer, sizeof(commentBuffer), ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4), ImGuiInputTextFlags_WordWrap))
					{
						for (const auto id : context.selectedHiders)
						{
							const auto it = context.score.hiders.find(id);
							if (it != context.score.hiders.end())
								it->second.comment = commentBuffer;
						}
						edited = true;
					}
					ImGui::NextColumn();
				}

				UI::endPropertyColumns();
			}
			ImGui::PopID();
		}

		if (edited)
		{
			context.pushHistory("Edited object", prev, context.score);
		}
	}

	void PresetsWindow::update(ScoreContext &context, PresetManager &presetManager)
	{
		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_DRAFTING_COMPASS, "presets")))
		{
			int removePattern = -1;

			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
								ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
			float filterWidth = ImGui::GetContentRegionAvail().x - UI::btnSmall.x - 2;

			presetFilter.Draw("##preset_filter",
							  filterWidth);
			ImGui::SameLine();
			if (ImGui::Button(ICON_FA_TIMES, UI::btnSmall))
				presetFilter.Clear();

			ImGui::PopStyleVar();
			ImGui::PopStyleColor();

			float presetButtonHeight = ImGui::GetFrameHeight();
			float windowHeight = ImGui::GetContentRegionAvail().y - presetButtonHeight -
				ImGui::GetStyle().WindowPadding.y;
			if (ImGui::BeginChild("presets_child_window", ImVec2(-1, windowHeight), true))
			{
				if (!presetManager.presets.size())
				{
					ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
					ImGui::TextWrapped("%s", getString("no_presets"));
					ImGui::PopStyleVar();
				}
				else
				{
					for (const auto &[id, preset] : presetManager.presets)
					{
						if (!presetFilter.PassFilter(preset.getName().c_str()))
							continue;

						ImGui::PushID(id);

						if (ImGui::Button(
							preset.getName().c_str(),
							ImVec2(ImGui::GetContentRegionAvail().x - UI::btnSmall.x - 2.0f,
								   presetButtonHeight)))
							presetManager.applyPreset(id, context);

						if (preset.description.size())
							UI::tooltip(preset.description.c_str());

						ImGui::SameLine();
						if (UI::transparentButton(ICON_FA_TRASH,
												  ImVec2(UI::btnSmall.x, presetButtonHeight)))
							removePattern = id;

						ImGui::PopID();
					}
				}
			}
			ImGui::EndChild();
			ImGui::Separator();

			const bool disable =
				!(context.selectedNotes.size() + context.selectedSpeedChanges.size() + context.selectedTimeSkips.size() + context.selectedHiders.size());
			ImGui::PushItemFlag(ImGuiItemFlags_Disabled, disable);
			ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1 - (0.5f * disable));
			if (ImGui::Button(getString("create_preset"), ImVec2(-1, presetButtonHeight)))
				dialogOpen = true;

			ImGui::PopStyleVar();
			ImGui::PopItemFlag();

			if (removePattern != -1)
				presetManager.removePreset(removePattern);
		}

		ImGui::End();

		if (dialogOpen)
		{
			ImGui::OpenPopup(MODAL_TITLE("create_preset"));
			dialogOpen = false;
		}

		if (updateCreationDialog() == DialogResult::Ok)
		{
			presetManager.createPreset(context.score,
									   context.selectedNotes,
									   context.selectedSpeedChanges,
									   context.selectedTimeSkips,
									   context.selectedHiders,
									   presetName,
									   presetDesc);
			presetName.clear();
			presetDesc.clear();
		}
	}

	DialogResult PresetsWindow::updateCreationDialog()
	{
		DialogResult result = DialogResult::None;

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(500, 300), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		if (ImGui::BeginPopupModal(MODAL_TITLE("create_preset"), NULL, ImGuiWindowFlags_NoResize))
		{
			ImVec2 padding = ImGui::GetStyle().WindowPadding;
			ImVec2 spacing = ImGui::GetStyle().ItemSpacing;

			float xPos = padding.x;
			float yPos = ImGui::GetWindowSize().y - UI::btnSmall.y - 2.0f - (padding.y * 2);

			ImGui::Text("%s", getString("name"));
			ImGui::SetNextItemWidth(-1);
			ImGui::InputText("##preset_name", &presetName);

			ImGui::Text("%s", getString("description"));
			ImGui::InputTextMultiline(
				"##preset_desc", &presetDesc,
				{-1, ImGui::GetContentRegionAvail().y - UI::btnSmall.y - 10.0f - padding.y});

			ImVec2 btnSz{(ImGui::GetContentRegionAvail().x - spacing.x - (padding.x * 0.5f)) /
							  2.0f,
						  ImGui::GetFrameHeight()};
			ImGui::SetCursorPos(ImVec2(xPos, yPos));
			if (ImGui::Button(getString("cancel"), btnSz) ||
				ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				result = DialogResult::Cancel;
				ImGui::CloseCurrentPopup();
			}

			ImGui::SameLine();
			ImGui::PushItemFlag(ImGuiItemFlags_Disabled, !presetName.size());
			ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1 - (0.5f * !presetName.size()));
			if (ImGui::Button(getString("confirm"), btnSz))
			{
				result = DialogResult::Ok;
				ImGui::CloseCurrentPopup();
			}

			ImGui::PopItemFlag();
			ImGui::PopStyleVar();
			ImGui::EndPopup();
		}

		return result;
	}

	DialogResult RecentFileNotFoundDialog::update()
	{
		DialogResult result{DialogResult::None};
		if (open)
		{
			ImGui::OpenPopup(MODAL_TITLE("file_not_found"));
			open = false;
		}

		std::string dialogText = IO::formatString("%s \"%s\" %s. %s",
												  getString("file_not_found_msg1"),
												  removeFilename.c_str(),
												  getString("file_not_found_msg2"),
												  getString("remove_recent_file_not_found"));

		float maxDialogSizeX{ImGui::GetMainViewport()->WorkSize.x * 0.80f};
		ImVec2 padding = ImGui::GetStyle().WindowPadding;
		ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
		ImVec2 textSize = ImGui::CalcTextSize(dialogText.c_str());

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(
			ImVec2(std::min(maxDialogSizeX, textSize.x + (padding.x * 2) + spacing.x), 0),
			ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		if (ImGui::BeginPopupModal(MODAL_TITLE("file_not_found"), NULL, ImGuiWindowFlags_NoResize))
		{
			ImGui::TextWrapped("%s", dialogText.c_str());

			// New line to move the buttons a bit down
			ImGui::Text("\n");

			ImVec2 btnSz{(ImGui::GetContentRegionAvail().x - spacing.x - (padding.x * 0.5f)) /
							  2.0f,
						  ImGui::GetFrameHeight()};
			btnSz.x = std::min(btnSz.x, 150.0f);

			// Right align buttons
			ImGui::SetCursorPos(
				ImVec2(ImGui::GetWindowSize().x - (btnSz.x * 2) - spacing.x - padding.x,
					   ImGui::GetCursorPosY()));

			if (ImGui::Button(getString("yes"), btnSz))
			{
				close();
				result = DialogResult::Yes;
			}

			ImGui::SameLine();
			if (ImGui::Button(getString("no"), btnSz))
			{
				close();
				result = DialogResult::No;
			}

			ImGui::EndPopup();
		}

		return result;
	}

	DialogResult UnsavedChangesDialog::update()
	{
		DialogResult result = DialogResult::None;
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(),
								ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(450, 200), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		if (ImGui::BeginPopupModal(MODAL_TITLE("unsaved_changes"), NULL, ImGuiWindowFlags_NoResize))
		{
			ImGui::Text("%s", getString("ask_save"));
			ImGui::Text("%s", getString("warn_unsaved"));

			ImVec2 padding = ImGui::GetStyle().WindowPadding;
			ImVec2 spacing = ImGui::GetStyle().ItemSpacing;

			float btnsHeight = ImGui::GetFrameHeight();
			float xPos = padding.x;
			float yPos = ImGui::GetWindowSize().y - btnsHeight - padding.y;
			ImGui::SetCursorPos(ImVec2(xPos, yPos));

			ImVec2 btnSz{(ImGui::GetContentRegionAvail().x - spacing.x - (padding.x * 0.5f)) / 3.0f,
						  btnsHeight};

			if (ImGui::Button(getString("save_changes"), btnSz) ||
				ImGui::IsKeyPressed(ImGuiKey_Enter))
			{
				close();
				result = DialogResult::Yes;
			}

			ImGui::SameLine();
			if (ImGui::Button(getString("discard_changes"), btnSz))
			{
				close();
				result = DialogResult::No;
			}

			ImGui::SameLine();
			if (ImGui::Button(getString("cancel"), btnSz) ||
				ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				close();
				result = DialogResult::Cancel;
			}

			ImGui::EndPopup();
		}

		return result;
	}

	void CopyHistoryWindow::update(ScoreContext &context, PresetManager &presetManager, CopyHistoryManager &historyManager, ScoreEditorTimeline *timeline)
	{
		if (open)
		{
			ImGui::OpenPopup(MODAL_TITLE("copy_history"));
			open = false;
		}

		ImGui::SetNextWindowSize(ImVec2(860, 620), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);

		ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.0f, 0.0f, 0.0f, 0.25f));

		bool isModalOpen = true;
		if (ImGui::BeginPopupModal(MODAL_TITLE("copy_history"), &isModalOpen, ImGuiWindowFlags_NoCollapse))
		{
			if (!isModalOpen || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				ImGui::CloseCurrentPopup();
			}

			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))
			{
				ImVec2 mousePos = ImGui::GetMousePos();
				ImVec2 winPos = ImGui::GetWindowPos();
				ImVec2 winSize = ImGui::GetWindowSize();
				if (mousePos.x < winPos.x || mousePos.x > winPos.x + winSize.x ||
					mousePos.y < winPos.y || mousePos.y > winPos.y + winSize.y)
				{
					ImGui::CloseCurrentPopup();
				}
			}

			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5, ImGui::GetStyle().ItemSpacing.y));
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));

			float filterWidth = ImGui::GetContentRegionAvail().x - 120.0f - UI::btnSmall.x - 10.0f;
			ImGui::Text(ICON_FA_SEARCH);
			ImGui::SameLine();
			historyFilter.Draw("##copy_history_filter", std::max(100.0f, filterWidth - 25.0f));
			if (ImGui::IsItemHovered())
				UI::tooltip("Filter copy history by notes, combo, or timestamp");
			ImGui::SameLine();
			if (ImGui::Button(ICON_FA_TIMES, UI::btnSmall))
				historyFilter.Clear();

			ImGui::PopStyleVar();
			ImGui::PopStyleColor();

			ImGui::SameLine();
			ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 110.0f - ImGui::GetStyle().WindowPadding.x);
			if (ImGui::Button(IO::concat(ICON_FA_TRASH, " Clear All", " ").c_str(), ImVec2(110.0f, UI::btnSmall.y)))
			{
				historyManager.clear();
			}

			ImGui::Separator();

			const auto& entries = historyManager.getEntries();
			if (entries.empty())
			{
				ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
				ImGui::TextWrapped("No copy history available yet. Select notes or modifiers and press Ctrl+C to add entries.");
				ImGui::PopStyleVar();
			}
			else
			{
				float tableHeight = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ItemSpacing.y;
				ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
				                            ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;

				if (ImGui::BeginTable("##copy_history_table", 3, tableFlags, ImVec2(-1, tableHeight)))
				{
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthFixed, 230.0f);
					ImGui::TableSetupColumn("Statistics & Info", ImGuiTableColumnFlags_WidthStretch);
					ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 190.0f);
					ImGui::TableHeadersRow();

					int removeId = -1;
					int pinToggleId = -1;

					for (const auto& entry : entries)
					{
						std::string filterSearch = entry.stats.formattedText + " " + entry.timestamp;
						if (!historyFilter.PassFilter(filterSearch.c_str()))
							continue;

						ImGui::PushID(entry.id);
						ImGui::TableNextRow(0, 134.0f);

						// Column 1: Thumbnail Preview (50% larger vertically)
						ImGui::TableSetColumnIndex(0);
						if (entry.thumbnail && entry.thumbnail->getID())
						{
							ImGui::Image((ImTextureID)(intptr_t)entry.thumbnail->getID(), ImVec2(220.0f, 126.0f), ImVec2(0, 0), ImVec2(1, 1));
							if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
							{
								context.doPasteData(entry.data, false);
								ImGui::SetClipboardText(IO::formatString("MikuMikuWorld for Aurora clipboard\n%s", entry.data.dump().c_str()).c_str());
								ImGui::CloseCurrentPopup();
							}
							if (ImGui::IsItemHovered())
								UI::tooltip("Double-click to paste this pattern onto the timeline");
						}
						else
						{
							ImGui::TextUnformatted("[No Preview]");
						}

						// Column 2: Statistics & Info
						ImGui::TableSetColumnIndex(1);
						ImGui::Text("Total: %d   Combo: %d   Modifiers: %d", entry.stats.total, entry.stats.combo, entry.stats.modifiers);
						ImGui::Spacing();
						ImGui::Text("Taps: %d   Holds: %d   Ticks: %d   Flicks: %d", entry.stats.taps, entry.stats.holds, entry.stats.ticks, entry.stats.flicks);
						ImGui::Spacing();

						// Clickable blue link to jump to copied location
						int meas = accumulateMeasures(entry.firstTick, TICKS_PER_BEAT, context.score.timeSignatures);
						std::string locationText = IO::formatString("%s%s Copied at %s (Measure %d)",
							entry.pinned ? (std::string(ICON_FA_THUMBTACK) + " [PINNED] ") : "",
							ICON_FA_MAP_MARKER_ALT, entry.timestamp.c_str(), meas);
						ImGui::PushStyleColor(ImGuiCol_Text, entry.pinned ? ImVec4(0.95f, 0.75f, 0.25f, 1.0f) : ImVec4(0.40f, 0.70f, 1.0f, 1.0f));
						ImGui::TextUnformatted(locationText.c_str());
						if (ImGui::IsItemHovered())
						{
							ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
							UI::tooltip(IO::formatString("Click to jump timeline to Measure %d (Tick %d)", meas, entry.firstTick).c_str());
						}
						if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
						{
							if (timeline)
							{
								timeline->scrollTimeline(context, entry.firstTick);
							}
							context.cursorTick = entry.firstTick;
						}
						ImGui::PopStyleColor();

						if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
						{
							context.doPasteData(entry.data, false);
							ImGui::SetClipboardText(IO::formatString("MikuMikuWorld for Aurora clipboard\n%s", entry.data.dump().c_str()).c_str());
							ImGui::CloseCurrentPopup();
						}

						// Column 3: Actions (4 rows)
						ImGui::TableSetColumnIndex(2);
						float actionBtnHeight = 25.0f;
						ImVec2 actionSpacing = ImVec2(0, 4.0f);
						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, actionSpacing);
						ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));

						// Row 1: Paste / Use Button + Copy Text Button
						float row1BtnWidth = ImGui::GetContentRegionAvail().x - UI::btnSmall.x - 5.0f;
						if (ImGui::Button(IO::concat(ICON_FA_PASTE, " Paste / Use", " ").c_str(), ImVec2(row1BtnWidth, actionBtnHeight)))
						{
							context.doPasteData(entry.data, false);
							ImGui::SetClipboardText(IO::formatString("MikuMikuWorld for Aurora clipboard\n%s", entry.data.dump().c_str()).c_str());
							ImGui::CloseCurrentPopup();
						}
						if (ImGui::IsItemHovered())
							UI::tooltip("Load this selection and attach to cursor for pasting");

						ImGui::SameLine(0, 5.0f);
						ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
						if (ImGui::Button(copiedFeedbackId == entry.id ? ICON_FA_CHECK : ICON_FA_COPY, ImVec2(UI::btnSmall.x, actionBtnHeight)))
						{
							ImGui::SetClipboardText(entry.stats.formattedText.c_str());
							copiedFeedbackId = entry.id;
						}
						if (ImGui::IsItemHovered())
							UI::tooltip(copiedFeedbackId == entry.id ? "Copied!" : "Copy formatted stats text");
						ImGui::PopStyleVar();

						// Row 2: Create Preset Button
						if (ImGui::Button(IO::concat(ICON_FA_DRAFTING_COMPASS, " Create Preset", " ").c_str(), ImVec2(-1, actionBtnHeight)))
						{
							pendingPresetData = entry.data;
							createPresetDialogOpen = true;
							ImGui::CloseCurrentPopup();
						}
						if (ImGui::IsItemHovered())
							UI::tooltip("Save pattern into Presets library");

						// Row 3: Pin / Unpin Button
						if (entry.pinned)
						{
							ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.45f, 0.65f, 1.0f));
							ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.25f, 0.55f, 0.75f, 1.0f));
							ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.15f, 0.40f, 0.60f, 1.0f));
							if (ImGui::Button(IO::concat(ICON_FA_THUMBTACK, " Unpin", " ").c_str(), ImVec2(-1, actionBtnHeight)))
							{
								pinToggleId = entry.id;
							}
							ImGui::PopStyleColor(3);
							if (ImGui::IsItemHovered())
								UI::tooltip("Unpin entry from top");
						}
						else
						{
							if (ImGui::Button(IO::concat(ICON_FA_THUMBTACK, " Pin", " ").c_str(), ImVec2(-1, actionBtnHeight)))
							{
								pinToggleId = entry.id;
							}
							if (ImGui::IsItemHovered())
								UI::tooltip("Pin entry to top");
						}

						// Row 4: Remove Button
						if (ImGui::Button(IO::concat(ICON_FA_TRASH, " Remove", " ").c_str(), ImVec2(-1, actionBtnHeight)))
						{
							removeId = entry.id;
						}
						if (ImGui::IsItemHovered())
							UI::tooltip("Remove from copy history");

						ImGui::PopStyleVar(2);

						ImGui::PopID();
					}

					ImGui::EndTable();

					if (pinToggleId != -1)
					{
						historyManager.togglePin(pinToggleId);
					}
					if (removeId != -1)
					{
						historyManager.removeEntry(removeId);
					}
				}
			}

			ImGui::EndPopup();
		}
		ImGui::PopStyleColor(); // ImGuiCol_ModalWindowDimBg

		if (createPresetDialogOpen)
		{
			ImGui::OpenPopup(MODAL_TITLE("create_preset_copy_history"));
			createPresetDialogOpen = false;
		}

		if (updateCreationDialog() == DialogResult::Ok)
		{
			if (presetName.size())
			{
				presetManager.createPresetFromData(pendingPresetData, presetName, presetDesc);
			}
			presetName.clear();
			presetDesc.clear();
			pendingPresetData.clear();
		}
	}

	DialogResult CopyHistoryWindow::updateCreationDialog()
	{
		DialogResult result = DialogResult::None;

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(500, 300), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		ImGui::SetNextWindowFocus();
		if (ImGui::BeginPopupModal(MODAL_TITLE("create_preset_copy_history"), NULL, ImGuiWindowFlags_NoResize))
		{
			ImVec2 padding = ImGui::GetStyle().WindowPadding;
			ImVec2 spacing = ImGui::GetStyle().ItemSpacing;

			float xPos = padding.x;
			float yPos = ImGui::GetWindowSize().y - UI::btnSmall.y - 2.0f - (padding.y * 2);

			ImGui::Text("%s", getString("name"));
			ImGui::SetNextItemWidth(-1);
			ImGui::InputText("##preset_name_copy_history", &presetName);

			ImGui::Text("%s", getString("description"));
			ImGui::InputTextMultiline(
				"##preset_desc_copy_history", &presetDesc,
				{-1, ImGui::GetContentRegionAvail().y - UI::btnSmall.y - 10.0f - padding.y});

			ImVec2 btnSz{(ImGui::GetContentRegionAvail().x - spacing.x - (padding.x * 0.5f)) /
							  2.0f,
						  ImGui::GetFrameHeight()};
			ImGui::SetCursorPos(ImVec2(xPos, yPos));
			if (ImGui::Button(getString("cancel"), btnSz) ||
				ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				result = DialogResult::Cancel;
				ImGui::CloseCurrentPopup();
			}

			ImGui::SameLine();
			ImGui::PushItemFlag(ImGuiItemFlags_Disabled, !presetName.size());
			ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1 - (0.5f * !presetName.size()));
			if (ImGui::Button(getString("confirm"), btnSz))
			{
				result = DialogResult::Ok;
				ImGui::CloseCurrentPopup();
			}

			ImGui::PopItemFlag();
			ImGui::PopStyleVar();
			ImGui::EndPopup();
		}

		return result;
	}

	DialogResult AboutDialog::update()
	{
		if (open)
		{
			ImGui::OpenPopup(MODAL_TITLE("about"));
			open = false;
		}

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(),
								ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(450, 250), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		if (ImGui::BeginPopupModal(MODAL_TITLE("about"), NULL, ImGuiWindowFlags_NoResize))
		{
			const auto current_year = std::chrono::year_month_day(std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())).year();
			ImGui::Text("MikuMikuWorld for Aurora\nCopyright (c) %d.\n\n"
						"This application is based on MikuMikuWorld for Chart Cyanvas.\nCopyright (C) 2023 Nanashi\n\n", current_year);
			ImGui::Separator();

			const auto okButtonHeight = ImGui::GetFrameHeight();

			ImGui::Text("Version %s", Application::getAppVersion().c_str());

			ImGui::SetCursorPos(
				{ImGui::GetStyle().WindowPadding.x,
				  ImGui::GetWindowSize().y - okButtonHeight - ImGui::GetStyle().WindowPadding.y});

			if (ImGui::Button("OK", {ImGui::GetContentRegionAvail().x, okButtonHeight}))
			{
				ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
				return DialogResult::Ok;
			}

			ImGui::EndPopup();
		}

		return DialogResult::None;
	}

	DialogResult FirstLaunchDialog::update()
	{
		DialogResult result = DialogResult::None;
		if (open)
		{
			ImGui::OpenPopup(MODAL_TITLE("how_to_use"));
			open = false;
		}

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(),
								ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(480, 0), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		if (ImGui::BeginPopupModal(MODAL_TITLE("how_to_use"), NULL, ImGuiWindowFlags_NoResize))
		{
			ImGui::TextWrapped("%s", getString("first_launch_prompt"));

			ImGui::Text("\n");

			ImVec2 padding = ImGui::GetStyle().WindowPadding;
			ImVec2 spacing = ImGui::GetStyle().ItemSpacing;

			ImVec2 btnSz{(ImGui::GetContentRegionAvail().x - spacing.x - (padding.x * 0.5f)) / 2.0f,
						  ImGui::GetFrameHeight()};
			btnSz.x = std::min(btnSz.x, 150.0f);

			// Right align buttons
			ImGui::SetCursorPos(
				ImVec2(ImGui::GetWindowSize().x - (btnSz.x * 2) - spacing.x - padding.x,
					   ImGui::GetCursorPosY()));

			if (ImGui::Button(getString("yes"), btnSz) || ImGui::IsKeyPressed(ImGuiKey_Enter))
			{
				close();
				result = DialogResult::Yes;
			}

			ImGui::SameLine();
			if (ImGui::Button(getString("no"), btnSz) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				close();
				result = DialogResult::No;
			}

			ImGui::EndPopup();
		}

		return result;
	}

	void DebugWindow::update(ScoreContext &context, ScoreEditorTimeline &timeline)
	{
		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_BUG, "debug")))
		{
			constexpr ImGuiTreeNodeFlags headerFlags = ImGuiTreeNodeFlags_DefaultOpen;
			constexpr ImGuiTreeNodeFlags treeNodeFlags = headerFlags | ImGuiTreeNodeFlags_Framed;
			if (ImGui::TreeNodeEx("Audio", treeNodeFlags))
			{
				if (ImGui::CollapsingHeader("Engine", headerFlags))
				{
					UI::beginPropertyColumns();
					UI::addReadOnlyProperty("Sample Rate", context.audio.getDeviceSampleRate());
					UI::addReadOnlyProperty("Channel Count", context.audio.getDeviceChannelCount());
					UI::addReadOnlyProperty(
						"Latency",
						IO::formatString("%.2fms", context.audio.getDeviceLatency() * 1'000));
					UI::endPropertyColumns();
				}

				if (ImGui::CollapsingHeader("Music", headerFlags))
				{
					UI::beginPropertyColumns();
					UI::addReadOnlyProperty("Music Initialized",
											boolToString(context.audio.isMusicInitialized()));
					UI::addReadOnlyProperty("Music Filename", context.audio.musicBuffer.name);

					float musicTime = context.audio.getMusicPosition(),
						musicLength = context.audio.getMusicLength();
					int musicTimeSeconds = static_cast<int>(musicTime),
						musicLengthSeconds = static_cast<int>(musicLength);
					UI::addReadOnlyProperty(
						"Music Time",
						IO::formatString(
							"%02d:%02d/%02d:%02d", musicTimeSeconds,
							static_cast<int>((musicTime - musicTimeSeconds) * 100),
							musicLengthSeconds,
							static_cast<int>((musicLength - musicLengthSeconds) * 100)));

					UI::addReadOnlyProperty("Sample Rate", context.audio.musicBuffer.sampleRate);
					UI::addReadOnlyProperty("Effective Sample Rate",
											context.audio.musicBuffer.effectiveSampleRate);
					UI::addReadOnlyProperty("Channel Count",
											context.audio.musicBuffer.channelCount);
					UI::endPropertyColumns();
				}

				if (ImGui::CollapsingHeader("Waveform", headerFlags))
				{
					UI::beginPropertyColumns();
					UI::addReadOnlyProperty("Waveform L",
											boolToString(!context.waveformL.isEmpty()));
					UI::addReadOnlyProperty("Waveform L Mip Count",
											context.waveformL.getUsedMipCount());
					UI::addReadOnlyProperty("Waveform L Samples",
											context.waveformL.mips->absoluteSamples.size());
					UI::addReadOnlyProperty("Waveform R",
											boolToString(!context.waveformR.isEmpty()));
					UI::addReadOnlyProperty("Waveform R Mip Count",
											context.waveformR.getUsedMipCount());
					UI::addReadOnlyProperty("Waveform R Samples",
											context.waveformL.mips->absoluteSamples.size());
					UI::endPropertyColumns();

					if (ImGui::Button("Re-Generate Waveform", {-1, UI::btnSmall.y}))
					{
						context.waveformL.generateMipChainsFromSampleBuffer(
							context.audio.musicBuffer, 0);
						context.waveformR.generateMipChainsFromSampleBuffer(
							context.audio.musicBuffer, 1);
					}
				}

				if (ImGui::CollapsingHeader("Sound Test", headerFlags))
				{
					constexpr ImGuiTableFlags tableFlags =
						ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
						ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
						ImGuiTableFlags_RowBg;

					const int rowHeight = ImGui::GetFrameHeight() + 5;

					if (ImGui::BeginTable("##sound_test_table", 3, tableFlags, {-1, 200}))
					{
						ImGui::TableSetupScrollFreeze(0, 1);
						ImGui::TableSetupColumn("Name");
						ImGui::TableSetupColumn("Duration (sec)", ImGuiTableColumnFlags_WidthFixed);
						ImGui::TableSetupColumn("Play/Stop", ImGuiTableColumnFlags_WidthFixed);
						ImGui::TableHeadersRow();

						for (size_t i = 0; i < arrayLength(SE_NAMES) * Audio::soundEffectsProfileCount; i++)
						{
							Audio::SoundInstance &sound = context.audio.debugSounds[i];

							ImGui::PushID(i);
							ImGui::TableNextRow(0, rowHeight);
							ImGui::TableSetColumnIndex(0);

							float ratio = sound.getCurrentFrame() / static_cast<float>(sound.getLengthInFrames());
							if (!sound.isPlaying())
								ratio = 0.0f;

							ImGui::ProgressBar(ratio, {-1, 0}, sound.name.c_str());

							float duration = sound.getDuration();
							int durationSecondsOnly = duration;
							float time = sound.isPlaying() ? sound.getCurrentTime() : 0.0f;
							int timeSecondsOnly = time;
							ImGui::TableSetColumnIndex(1);
							ImGui::Text("%02d:%02d/%02d:%02d", timeSecondsOnly,
										static_cast<int>((time - timeSecondsOnly) * 100),
										durationSecondsOnly,
										static_cast<int>((duration - durationSecondsOnly) * 100));

							ImGui::TableSetColumnIndex(2);
							if (UI::transparentButton(ICON_FA_PLAY, UI::btnSmall))
							{
								sound.seek(0);
								sound.play();
							}

							ImGui::SameLine();
							ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
							ImGui::SameLine();
							if (UI::transparentButton(ICON_FA_STOP, UI::btnSmall))
								sound.stop();

							ImGui::PopID();
						}

						ImGui::EndTable();
					}
				}

				ImGui::TreePop();
			}

			if (ImGui::TreeNodeEx("Timeline", treeNodeFlags))
			{
				timeline.debug(context);
				ImGui::TreePop();
			}
		}

		ImGui::End();
	}

	void SettingsWindow::updateKeyConfig(MultiInputBinding *bindings[], int count)
	{
		if (count <= 0 || !bindings)
			return;

		if (selectedBindingIndex >= count)
			selectedBindingIndex = 0;

		const ImVec2 size = ImVec2(-1, ImGui::GetContentRegionAvail().y * 0.7);
		const ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersOuter |
			ImGuiTableFlags_BordersInnerH |
			ImGuiTableFlags_ScrollY |
			ImGuiTableFlags_RowBg;

		const ImGuiSelectableFlags selectionFlags = ImGuiSelectableFlags_SpanAllColumns |
			ImGuiSelectableFlags_AllowOverlap;
		const int rowHeight = ImGui::GetFrameHeight() + 5;

		if (ImGui::BeginTable("##commands_table", 2, tableFlags, size))
		{
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(getString("action"));
			ImGui::TableSetupColumn(getString("keys"));
			ImGui::TableHeadersRow();

			for (int i = 0; i < count; ++i)
			{
				if (!bindings[i]) continue;
				ImGui::TableNextRow(0, rowHeight);

				ImGui::TableSetColumnIndex(0);
				ImGui::PushID(i);
				if (ImGui::Selectable(getString(bindings[i]->name), i == selectedBindingIndex,
									  selectionFlags))
					selectedBindingIndex = i;

				ImGui::PopID();
				ImGui::TableSetColumnIndex(1);
				ImGui::Text("%s", ToFullShortcutsString(*bindings[i]).c_str());
			}
			ImGui::EndTable();
		}
		ImGui::Separator();

		if (selectedBindingIndex >= 0 && selectedBindingIndex < count && bindings[selectedBindingIndex])
		{
			int deleteBinding = -1;
			int moveIndex = -1;
			int moveDirection = 0;
			const bool canAdd = bindings[selectedBindingIndex]->count < 4;

			const float btnHeight = ImGui::GetFrameHeight();

			UI::beginPropertyColumns();
			ImGui::Text("%s", getString(bindings[selectedBindingIndex]->name));
			ImGui::NextColumn();

			if (!canAdd)
				UI::beginNextItemDisabled();

			if (ImGui::Button(getString("add"), {-1, btnHeight}))
			{
				bindings[selectedBindingIndex]->addBinding(InputBinding{});
				listeningForInput = true;
				inputTimer.reset();
				editBindingIndex = bindings[selectedBindingIndex]->count - 1;
			}

			if (!canAdd)
				UI::endNextItemDisabled();

			UI::endPropertyColumns();

			ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5, 5));
			ImGui::BeginChild("##binding_keys_edit_window", ImVec2(-1, -1), true);

			float btnWidth = (UI::btnSmall.x * 2) + 100 + (ImGui::GetStyle().ItemSpacing.x * 3);
			for (int b = 0; b < bindings[selectedBindingIndex]->count; ++b)
			{
				const bool canMoveDown = !(bindings[selectedBindingIndex]->count <= b + 1);
				const bool canMoveUp = !(b < 1);
				ImGui::PushID(b);

				std::string buttonText = ToShortcutString(bindings[selectedBindingIndex]->bindings[b]);
				if (!buttonText.size())
					buttonText = getString("none");

				if (listeningForInput && editBindingIndex == b)
					buttonText = getString("cmd_key_listen");

				if (ImGui::Button(buttonText.c_str(),
								  ImVec2(ImGui::GetContentRegionAvail().x - btnWidth, btnHeight)))
				{
					listeningForInput = true;
					inputTimer.reset();
					editBindingIndex = b;
				}

				ImGui::SameLine();
				if (!canMoveUp)
					UI::beginNextItemDisabled();
				if (ImGui::Button(ICON_FA_CARET_UP, {btnHeight, btnHeight}))
				{
					moveIndex = b;
					moveDirection = -1;
				}
				if (!canMoveUp)
					UI::endNextItemDisabled();

				ImGui::SameLine();
				if (!canMoveDown)
					UI::beginNextItemDisabled();
				if (ImGui::Button(ICON_FA_CARET_DOWN, {btnHeight, btnHeight}))
				{
					moveIndex = b;
					moveDirection = 1;
				}
				if (!canMoveDown)
					UI::endNextItemDisabled();

				ImGui::SameLine();
				if (ImGui::Button(getString("remove"), {-1, btnHeight}))
					deleteBinding = b;

				ImGui::PopID();
			}
			ImGui::EndChild();
			ImGui::PopStyleVar();
			ImGui::PopStyleColor();

			if (moveIndex > -1)
			{
				listeningForInput = false;
				if (moveDirection == -1)
					bindings[selectedBindingIndex]->moveUp(moveIndex);
				if (moveDirection == 1)
					bindings[selectedBindingIndex]->moveDown(moveIndex);
			}

			if (deleteBinding > -1)
			{
				listeningForInput = false;
				bindings[selectedBindingIndex]->removeAt(deleteBinding);
			}
		}

		if (listeningForInput)
		{
			if (inputTimer.elapsed() >= inputTimeoutSeconds)
			{
				listeningForInput = false;
				editBindingIndex = -1;
			}
			else
			{
				for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_MouseLeft; ++key)
				{
					bool isCtrl = key == ImGuiKey_LeftCtrl ||
						key == ImGuiKey_RightCtrl ||
						key == ImGuiMod_Ctrl;
					bool isShift = key == ImGuiKey_LeftShift ||
						key == ImGuiKey_RightShift ||
						key == ImGuiMod_Shift;
					bool isAlt = key == ImGuiKey_LeftAlt ||
						key == ImGuiKey_RightAlt ||
						key == ImGuiMod_Alt;
					bool isSuper = key == ImGuiKey_LeftSuper ||
						key == ImGuiKey_RightSuper ||
						key == ImGuiMod_Super;

					// execute if a non-modifier key is tapped
					if (ImGui::IsKeyPressed((ImGuiKey)key) &&
						!isCtrl &&
						!isShift &&
						!isAlt &&
						!isSuper)
					{
						if (selectedBindingIndex >= 0 && selectedBindingIndex < count && bindings[selectedBindingIndex] &&
							editBindingIndex >= 0 && editBindingIndex < bindings[selectedBindingIndex]->count && editBindingIndex < 4)
						{
							bindings[selectedBindingIndex]->bindings[editBindingIndex] = InputBinding((ImGuiKey)key, ImGui::GetIO().KeyMods);
						}
						listeningForInput = false;
						editBindingIndex = -1;
					}
				}
			}
		}
	}

	void SettingsWindow::update(ScoreContext &context)
	{
		if (open)
		{
			ImGui::OpenPopup(MODAL_TITLE("settings"));
			open = false;
		}

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(),
								ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(750, 800), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 10));

		if (ImGui::BeginPopupModal(MODAL_TITLE("settings"), NULL, ImGuiWindowFlags_NoResize))
		{
			const ImVec2 padding = ImGui::GetStyle().WindowPadding;
			const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
			const ImVec2 confirmBtnPos = ImGui::GetWindowSize() + ImVec2(-100, -UI::btnNormal.y) - padding;
			ImGui::BeginChild("##settings_panel", ImGui::GetContentRegionAvail() - ImVec2(0, UI::btnNormal.y + padding.y));

			if (ImGui::BeginTabBar("##settings_tabs"))
			{
				if (ImGui::BeginTabItem(IMGUI_TITLE("", "general")))
				{
					if (ImGui::CollapsingHeader(getString("language"),
												ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("language");
						UI::propertyLabel(getString("language"));

						std::string curr = getString("auto");
						auto langIt = Localization::languages.find(config.language);
						if (langIt != Localization::languages.end())
							curr = langIt->second->getString("language_name");

						if (ImGui::BeginCombo("##language", curr.c_str()))
						{
							if (ImGui::Selectable(getString("auto"), config.language == "auto"))
								config.language = "auto";

							for (const auto &[code, language] : Localization::languages)
							{
								const bool selected = curr == code;
								std::string str = language->getString("language_name");

								if (ImGui::Selectable(str.c_str(), selected))
									config.language = code;
							}

							ImGui::EndCombo();
						}

						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("auto_save"),
												ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("auto_save");
						UI::addCheckboxProperty(getString("auto_save_enable"),
												config.autoSaveEnabled);
						UI::addIntProperty(getString("auto_save_interval"),
										   config.autoSaveInterval);
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("copy_history"),
												ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("copy_history");
						UI::addIntProperty(getString("max_copy_history_entries"),
										   config.maxCopyHistoryEntries,
										   5, 100);
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("theme"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("theme");
						UI::addSelectProperty(getString("base_theme"),
											  config.baseTheme,
											  baseThemes,
											  (int)BaseTheme::BASE_THEME_MAX);
						UI::endPropertyColumns();

						ImGui::TextWrapped("%s", getString("accent_color_help"));
						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);

						for (int i = 0; i < UI::accentColors.size(); ++i)
						{
							bool apply = false;
							std::string id = i == config.accentColor ? ICON_FA_CHECK
								: i == 0 ? "C"
								: "##" + std::to_string(i);
							ImGui::PushStyleColor(ImGuiCol_Button, UI::accentColors[i]);
							ImGui::PushStyleColor(ImGuiCol_ButtonHovered, UI::accentColors[i]);
							ImGui::PushStyleColor(ImGuiCol_ButtonActive, UI::accentColors[i]);

							apply = ImGui::Button(id.c_str(), UI::btnNormal);

							ImGui::PopStyleColor(3);

							if ((i < UI::accentColors.size() - 1) &&
								ImGui::GetCursorPosX() < ImGui::GetWindowSize().x - UI::btnNormal.x - 50.0f)
							{
								ImGui::SameLine();
							}

							if (apply)
							{
								config.accentColor = i;
							}
						}
						ImGui::PopStyleVar(2);

						ImGui::Separator();

						ImVec4 &customColor = UI::accentColors[0];
						float col[]
						{
							customColor.x,
							customColor.y,
							customColor.z
						};
						static ColorDisplay displayMode = ColorDisplay::HEX;

						ImGui::Text("%s", getString("select_accent_color"));
						UI::beginPropertyColumns("select_accent_color");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##color_display_mode",
											  colorDisplayStr[(int)displayMode]))
						{
							for (int i = 0; i < 3; ++i)
							{
								const bool selected = (int)displayMode == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									displayMode = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}
						ImGui::NextColumn();
						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags flags = 1 << (20 + (int)displayMode);
						if (ImGui::ColorEdit3("##custom_accent_color", col, flags))
						{
							customColor.x = col[0];
						}
						customColor.y = col[1];
						customColor.z = col[2];

						UI::endPropertyColumns();
						ImGui::PopStyleVar();
					}

					if (ImGui::CollapsingHeader(getString("video"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						bool vsync = Application::windowState.vsync;
						UI::beginPropertyColumns("video");
						UI::addCheckboxProperty(getString("vsync"), Application::windowState.vsync);
						UI::endPropertyColumns();

						if (vsync != Application::windowState.vsync)
							glfwSwapInterval(Application::windowState.vsync ? 1 : 0);
					}

					if (ImGui::CollapsingHeader(getString("audio"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("audio");
						UI::addSelectProperty(getString("notes_se"),
											  config.seProfileIndex,
											  Audio::soundEffectsProfileNamesPtrs.data(),
											  (int)Audio::soundEffectsProfileCount);
						UI::addCheckboxProperty(getString("metronome"), config.metronome);
						float prevVol = config.metronomeVolume;
						UI::addPercentSliderProperty(getString("volume_metronome"), config.metronomeVolume);
						if (prevVol != config.metronomeVolume)
						{
							context.audio.setMetronomeVolume(config.metronomeVolume);
						}
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("noteskin"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("noteskin");
						if (UI::addSelectProperty(getString("noteskin"),
												  config.noteskinIndex,
												  ResourceManager::noteskinNamesPtrs.data(),
												  (int)ResourceManager::noteskinCount))
						{
							config.noteskinIndex = std::clamp(config.noteskinIndex, 0, (int)ResourceManager::noteskinCount - 1);
							ResourceManager::loadNoteskin(Application::getAppDir(), ResourceManager::noteskinNames[config.noteskinIndex]);
						}
						UI::endPropertyColumns();
					}

					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem(IMGUI_TITLE("", "timeline")))
				{
					if (ImGui::CollapsingHeader(getString("timeline"),
												ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("timeline");
						UI::addIntProperty(getString("lane_width"),
										   config.timelineWidth,
										   "%dpx",
										   MIN_LANE_WIDTH,
										   MAX_LANE_WIDTH);

						UI::addPercentSliderProperty(getString("lanes_opacity"),
													 config.laneOpacity);

						ImGui::Separator();

						// Lane color selector
						static ColorDisplay colorCoordinatesModeForLaneColor = ColorDisplay::HEX;

						UI::endPropertyColumns();

						ImGui::Text("%s", getString("select_lane_color"));

						UI::beginPropertyColumns("select_lane_color");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##lane_color_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForLaneColor]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForLaneColor == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForLaneColor = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags laneColorChoiceFlags = 1 << (20 + (int)colorCoordinatesModeForLaneColor);

						float laneColor[]
						{
							config.laneColor.r,
							config.laneColor.g,
							config.laneColor.b,
						};
						if (ImGui::ColorEdit3("##custom_lane_color", laneColor, laneColorChoiceFlags))
						{
							config.laneColor.r = laneColor[0];
							config.laneColor.g = laneColor[1];
							config.laneColor.b = laneColor[2];
						}

						UI::endPropertyColumns();
						ImGui::PopStyleVar();

						ImGui::Separator();

						// Sublane color selector
						static ColorDisplay colorCoordinatesModeForSubLaneColor = ColorDisplay::HEX;

						UI::endPropertyColumns();
						ImGui::Text("%s", getString("select_sublane_color"));
						UI::beginPropertyColumns("select_sublane_color");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##sub_lane_color_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForSubLaneColor]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForSubLaneColor == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForSubLaneColor = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags subLaneColorChoiceFlags = 1 << (20 + (int)colorCoordinatesModeForSubLaneColor);

						float subLaneColor[]
						{
							config.subLaneColor.r,
							config.subLaneColor.g,
							config.subLaneColor.b,
						};
						if (ImGui::ColorEdit3("##custom_sub_lane_color", subLaneColor, subLaneColorChoiceFlags))
						{
							config.subLaneColor.r = subLaneColor[0];
							config.subLaneColor.g = subLaneColor[1];
							config.subLaneColor.b = subLaneColor[2];
						}

						UI::endPropertyColumns();
						ImGui::PopStyleVar();

						ImGui::Separator();

						// Main lane color selector
						static ColorDisplay colorCoordinatesModeForMainLaneColor = ColorDisplay::HEX;

						UI::endPropertyColumns();
						ImGui::Text("%s", getString("select_mainlane_color"));
						UI::beginPropertyColumns("select_mainlane_color");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##main_lane_color_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForMainLaneColor]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForMainLaneColor == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForMainLaneColor = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags mainLaneColorChoiceFlags = 1 << (20 + (int)colorCoordinatesModeForMainLaneColor);

						float mainLaneColor[]
						{
							config.mainLaneColor.r,
							config.mainLaneColor.g,
							config.mainLaneColor.b,
						};
						if (ImGui::ColorEdit3("##custom_main_lane_color", mainLaneColor, mainLaneColorChoiceFlags))
						{
							config.mainLaneColor.r = mainLaneColor[0];
							config.mainLaneColor.g = mainLaneColor[1];
							config.mainLaneColor.b = mainLaneColor[2];
						}

						UI::endPropertyColumns();
						ImGui::PopStyleVar();

						ImGui::Separator();

						// Speed Change Lane Color 1 selector
						static ColorDisplay colorCoordinatesModeForScLaneColor1 = ColorDisplay::HEX;
						ImGui::Text("Speed Change Lane Color 1 (-5 / 5)");
						UI::beginPropertyColumns("select_sc_lane_color1");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##sc_lane_color1_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForScLaneColor1]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForScLaneColor1 == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForScLaneColor1 = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags scLaneColor1Flags = 1 << (20 + (int)colorCoordinatesModeForScLaneColor1);

						float scLaneColor1[]
						{
							config.speedChangeLaneColor1.r,
							config.speedChangeLaneColor1.g,
							config.speedChangeLaneColor1.b,
						};
						if (ImGui::ColorEdit3("##custom_sc_lane_color1", scLaneColor1, scLaneColor1Flags))
						{
							config.speedChangeLaneColor1.r = scLaneColor1[0];
							config.speedChangeLaneColor1.g = scLaneColor1[1];
							config.speedChangeLaneColor1.b = scLaneColor1[2];
						}

						UI::endPropertyColumns();
						ImGui::PopStyleVar();

						ImGui::Separator();

						// Speed Change Lane Color 2 selector
						static ColorDisplay colorCoordinatesModeForScLaneColor2 = ColorDisplay::HEX;
						ImGui::Text("Speed Change Lane Color 2 (-4.5 / 4.5)");
						UI::beginPropertyColumns("select_sc_lane_color2");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##sc_lane_color2_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForScLaneColor2]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForScLaneColor2 == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForScLaneColor2 = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags scLaneColor2Flags = 1 << (20 + (int)colorCoordinatesModeForScLaneColor2);

						float scLaneColor2[]
						{
							config.speedChangeLaneColor2.r,
							config.speedChangeLaneColor2.g,
							config.speedChangeLaneColor2.b,
						};
						if (ImGui::ColorEdit3("##custom_sc_lane_color2", scLaneColor2, scLaneColor2Flags))
						{
							config.speedChangeLaneColor2.r = scLaneColor2[0];
							config.speedChangeLaneColor2.g = scLaneColor2[1];
							config.speedChangeLaneColor2.b = scLaneColor2[2];
						}

						UI::endPropertyColumns();
						ImGui::PopStyleVar();

						ImGui::Separator();

						// Measure/beat color selector
						static ColorDisplay colorCoordinatesModeForMeasureAndBeatColor = ColorDisplay::HEX;

						UI::endPropertyColumns();
						ImGui::Text("%s", getString("select_measure_and_beat_color"));
						UI::beginPropertyColumns("select_measure_and_beat_color");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##measure_and_beat_color_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForMeasureAndBeatColor]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForMeasureAndBeatColor == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForMeasureAndBeatColor = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags measureAndBeatColorChoiceFlags = 1 << (20 + (int)colorCoordinatesModeForMeasureAndBeatColor);

						float measureAndBeatColor[]
						{
							config.measureAndBeatColor.r,
							config.measureAndBeatColor.g,
							config.measureAndBeatColor.b,
						};
						if (ImGui::ColorEdit3("##custom_measure_and_beat_color", measureAndBeatColor, measureAndBeatColorChoiceFlags))
						{
							config.measureAndBeatColor.r = measureAndBeatColor[0];
							config.measureAndBeatColor.g = measureAndBeatColor[1];
							config.measureAndBeatColor.b = measureAndBeatColor[2];
						}

						UI::endPropertyColumns();
						ImGui::PopStyleVar();

						ImGui::Separator();

						// Divider color selector
						static ColorDisplay colorCoordinatesModeForDividerColor = ColorDisplay::HEX;

						UI::endPropertyColumns();
						ImGui::Text("%s", getString("select_divider_color"));
						UI::beginPropertyColumns("select_divider_color");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##divider_color_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForDividerColor]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForDividerColor == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForDividerColor = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags dividerColorChoiceFlags = 1 << (20 + (int)colorCoordinatesModeForDividerColor);

						float dividerColor[]
						{
							config.dividerColor.r,
							config.dividerColor.g,
							config.dividerColor.b,
						};
						if (ImGui::ColorEdit3("##custom_divider_color", dividerColor, dividerColorChoiceFlags))
						{
							config.dividerColor.r = dividerColor[0];
							config.dividerColor.g = dividerColor[1];
							config.dividerColor.b = dividerColor[2];
						}

						UI::endPropertyColumns();
						ImGui::PopStyleVar();

						ImGui::Separator();

						// Waveform color selector
						UI::beginPropertyColumns("draw_waveform");
						UI::addCheckboxProperty(getString("draw_waveform"), config.drawWaveform);

						static ColorDisplay colorCoordinatesModeForWaveformColor = ColorDisplay::HEX;

						UI::endPropertyColumns();
						ImGui::Text("%s", getString("select_waveform_color"));
						UI::beginPropertyColumns("select_waveform_color");
						UI::propertyLabel(getString("display_mode"));
						if (ImGui::BeginCombo("##waveform_color_display_mode",
											  colorDisplayStr[(int)colorCoordinatesModeForWaveformColor]))
						{
							for (uint8_t i = 0; i < 3; ++i)
							{
								const bool selected = (int)colorCoordinatesModeForWaveformColor == i;
								if (ImGui::Selectable(colorDisplayStr[i], selected))
									colorCoordinatesModeForWaveformColor = (ColorDisplay)i;
							}

							ImGui::EndCombo();
						}

						ImGui::NextColumn();

						UI::propertyLabel(getString("custom_color"));

						ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
											ImVec2(ImGui::GetStyle().ItemSpacing.x + 3, 15));
						ImGuiColorEditFlags waveformColorChoiceFlags = 1 << (20 + (int)colorCoordinatesModeForWaveformColor);

						float waveformColor[]
						{
							config.waveformColor.r,
							config.waveformColor.g,
							config.waveformColor.b,
						};
						if (ImGui::ColorEdit3("##custom_waveform_color", waveformColor, waveformColorChoiceFlags))
						{
							config.waveformColor.r = waveformColor[0];
							config.waveformColor.g = waveformColor[1];
							config.waveformColor.b = waveformColor[2];
						}

						ImGui::PopStyleVar();
						UI::endPropertyColumns();

						UI::beginPropertyColumns("waveform_opacity");

						UI::addPercentSliderProperty(getString("waveform_opacity"),
													 config.waveformOpacity);

						ImGui::Separator();

						UI::addCheckboxProperty(getString("return_to_last_tick"), config.returnToLastSelectedTickOnPause);
						UI::addCheckboxProperty(getString("cursor_auto_scroll"), config.followCursorInPlayback);
						UI::addPercentSliderProperty(getString("cursor_auto_scroll_amount"), config.cursorPositionThreshold);
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("scrolling"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("scrolling");
						UI::addFloatProperty(getString("scroll_speed_normal"),
											 config.scrollSpeedNormal,
											 "%.1fx");
						UI::addFloatProperty(getString("scroll_speed_shift"),
											 config.scrollSpeedShift,
											 "%.1fx");
						config.scrollSpeedNormal = std::max(0.1f, config.scrollSpeedNormal);
						config.scrollSpeedShift = std::max(0.1f, config.scrollSpeedShift);
						ImGui::Separator();

						UI::addCheckboxProperty(getString("use_smooth_scroll"), config.useSmoothScrolling);
						UI::addSliderProperty(getString("smooth_scroll_time"),
											  config.smoothScrollingTime,
											  10.0f,
											  150.0f,
											  "%.2fms");
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("background"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("background");
						UI::addCheckboxProperty(getString("draw_background"),
												config.drawBackground);

						std::string backgroundFile = config.backgroundImage;
						const int result = UI::addFileProperty(getString("background_image"), backgroundFile);
						if (result == 1)
						{
							config.backgroundImage = backgroundFile;
							isBackgroundChangePending = true;
						}
						else if (result == 2)
						{
							IO::FileDialog fileDialog("Open Image File", Application::windowState.windowHandle);

							if (fileDialog.openFile() == IO::FileDialogResult::OK)
							{
								config.backgroundImage = fileDialog.outputFilename;
								isBackgroundChangePending = true;
							}
						}

						UI::addPercentSliderProperty(getString("background_brightnes"),
													 config.backgroundBrightness);
						ImGui::Separator();

						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("hold_extension"),
												ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("hold_extension");
						UI::addFloatProperty(getString("hold_extension_max_measure_count"),
											 config.hold_extension_max_measure_count,
											 "%.1f");
						UI::addPercentSliderProperty(getString("hold_extension_beat_weight"),
													 config.hold_extension_beat_weight);
						UI::addPercentSliderProperty(getString("hold_extension_lane_weight"),
													 config.hold_extension_lane_weight);
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("statistics"),
												ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("statistics");
						UI::addPercentSliderProperty(getString("hold_mid_npm_weight"),
													 config.hold_mid_npm_weight);
						context.scoreStats.calculateStats(context.score, context.cursorTick);
						ImGui::Separator();

						UI::addCheckboxProperty(getString("taps"), config.statsShowTaps);
						UI::addCheckboxProperty(getString("flicks"), config.statsShowFlicks);
						UI::addCheckboxProperty(getString("holds"), config.statsShowHolds);
						UI::addCheckboxProperty(getString("steps"), config.statsShowHoldTicks);
						UI::addCheckboxProperty(getString("speed_changes"), config.statsShowModifiers);
						UI::addCheckboxProperty(getString("speed_changes_only"), config.statsShowSpeedChanges);
						UI::addCheckboxProperty(getString("time_skips"), config.statsShowTimeSkips);
						UI::addCheckboxProperty(getString("note_hiders"), config.statsShowNoteHiders);
						UI::addCheckboxProperty(getString("connector_hiders"), config.statsShowConnectorHiders);
						UI::addCheckboxProperty(getString("sublayers"), config.statsShowSublayers);
						UI::addCheckboxProperty(getString("hidden_notes"), config.statsShowHiddenNotes);
						UI::addCheckboxProperty(getString("total"), config.statsShowTotal);
						UI::addCheckboxProperty(getString("combo"), config.statsShowCombo);
						UI::addCheckboxProperty(getString("notes_per_minute"), config.statsShowNpm);
						UI::addCheckboxProperty(getString("notes_per_second"), config.statsShowNps);
						UI::addCheckboxProperty(getString("average_difficulty"), config.statsShowAvgDiff);
						UI::addCheckboxProperty(getString("hardest_segment"), config.statsShowHardestSegment);
						UI::addCheckboxProperty(getString("easiest_segment"), config.statsShowEasiestSegment);
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("advanced"),
												ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("advanced");
						UI::addCheckboxProperty(getString("show_tick_in_properties"),
												config.showTickInProperties);
						UI::addFloatProperty(getString("base_health_per_minute"),
											 config.base_health_per_minute, "%.1f", 0.f, 1000.f, 1.f, 5.f);
						UI::addFloatProperty(getString("health_npm_threshold"),
											 config.health_npm_threshold, "%.1f", 1.f, 1000.f, 1.f, 10.f);
						UI::addIntProperty(getString("double_interpolation_density"),
										   config.doubleInterpolationDensity, 1, 1000);
						UI::endPropertyColumns();
					}

					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem(IMGUI_TITLE("", "preview")))
				{
					if (ImGui::CollapsingHeader(getString("noteskin"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("preview_noteskin_cols");
						if (UI::addSelectProperty(getString("preview_noteskin"),
												  config.previewNoteskinIndex,
												  ResourceManager::noteskinNamesPtrs.data(),
												  (int)ResourceManager::noteskinCount))
						{
							config.previewNoteskinIndex = std::clamp(config.previewNoteskinIndex, 0, (int)ResourceManager::noteskinCount - 1);
							ResourceManager::loadPreviewNoteskin(Application::getAppDir(), ResourceManager::noteskinNames[config.previewNoteskinIndex]);
						}
						if (UI::addSelectProperty(getString("preview_stageskin"),
												  config.previewStageskinIndex,
												  ResourceManager::stageskinNamesPtrs.data(),
												  (int)ResourceManager::stageskinCount))
						{
							config.previewStageskinIndex = std::clamp(config.previewStageskinIndex, 0, (int)ResourceManager::stageskinCount - 1);
							ResourceManager::loadStageskin(Application::getAppDir(), ResourceManager::stageskinNames[config.previewStageskinIndex]);
						}
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("preview"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("preview_general_cols");
						UI::addFloatProperty(getString("preview_note_speed"), config.previewNoteSpeed, "%.1f", 1.0f, 20.0f, 0.1f, 0.5f);

						float noteSizePct = config.previewNoteSize * 100.0f;
						UI::propertyLabel(getString("preview_note_size"));
						if (ImGui::SliderFloat("##settings_preview_note_size", &noteSizePct, 50.0f, 200.0f, "%.0f%%"))
						{
							config.previewNoteSize = std::clamp(noteSizePct / 100.0f, 0.5f, 2.0f);
						}
						ImGui::NextColumn();

						float particleSizePct = config.previewParticleSize * 100.0f;
						UI::propertyLabel(getString("preview_particle_size"));
						if (ImGui::SliderFloat("##settings_preview_particle_size", &particleSizePct, 25.0f, 200.0f, "%.0f%%"))
						{
							config.previewParticleSize = std::clamp(particleSizePct / 100.0f, 0.25f, 2.0f);
						}
						ImGui::NextColumn();

						float laneBallSizePct = config.previewLaneBallSize * 100.0f;
						UI::propertyLabel(getString("preview_lane_ball_size"));
						if (ImGui::SliderFloat("##settings_preview_lane_ball_size", &laneBallSizePct, 25.0f, 200.0f, "%.0f%%"))
						{
							config.previewLaneBallSize = std::clamp(laneBallSizePct / 100.0f, 0.25f, 2.0f);
						}
						ImGui::NextColumn();

						float starSprayDistPct = config.previewStarSprayDistance * 100.0f;
						UI::propertyLabel(getString("preview_star_spray_distance"));
						if (ImGui::SliderFloat("##settings_preview_star_spray_dist", &starSprayDistPct, 25.0f, 200.0f, "%.0f%%"))
						{
							config.previewStarSprayDistance = std::clamp(starSprayDistPct / 100.0f, 0.25f, 2.0f);
						}
						ImGui::NextColumn();

						UI::addPercentSliderProperty(getString("preview_connector_opacity"), config.previewConnectorOpacity);
						UI::addCheckboxProperty(getString("preview_show_guides"), config.previewShowGuides);
						UI::addCheckboxProperty(getString("preview_lock_playback"), config.previewLockPlayback);
						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("background"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("preview_background_cols");
						UI::addCheckboxProperty(getString("draw_background"), config.previewDrawBackground);

						std::string prevBgFile = config.previewBackgroundImage;
						const int bgRes = UI::addFileProperty(getString("background_image"), prevBgFile);
						if (bgRes == 1)
						{
							config.previewBackgroundImage = prevBgFile;
						}
						else if (bgRes == 2)
						{
							IO::FileDialog fileDialog("Open Image File", Application::windowState.windowHandle);
							if (fileDialog.openFile() == IO::FileDialogResult::OK)
							{
								config.previewBackgroundImage = fileDialog.outputFilename;
							}
						}

						UI::addPercentSliderProperty(getString("preview_background_blur"), config.previewBackgroundBlur);

						UI::propertyLabel(getString("preview_background_mask"));
						float maskCol[4] = {
							config.previewBackgroundMask.r,
							config.previewBackgroundMask.g,
							config.previewBackgroundMask.b,
							config.previewBackgroundMask.a
						};
						if (ImGui::ColorEdit4("##preview_bg_mask", maskCol,
							ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf))
						{
							config.previewBackgroundMask.r = maskCol[0];
							config.previewBackgroundMask.g = maskCol[1];
							config.previewBackgroundMask.b = maskCol[2];
							config.previewBackgroundMask.a = maskCol[3];
						}
						ImGui::NextColumn();

						UI::endPropertyColumns();
					}

					if (ImGui::CollapsingHeader(getString("preview_effect_colors"), ImGuiTreeNodeFlags_DefaultOpen))
					{
						UI::beginPropertyColumns("preview_colors_cols");
						auto addColorRow = [](const char* label, const char* id, Color& c) {
							UI::propertyLabel(label);
							float col[3] = { c.r, c.g, c.b };
							if (ImGui::ColorEdit3(id, col, ImGuiColorEditFlags_DisplayHex))
							{
								c.r = col[0];
								c.g = col[1];
								c.b = col[2];
							}
							ImGui::NextColumn();
						};
						auto addParticleGroup = [&](const char* prefix, const char* idPrefix, ParticleColorSet& ps) {
							std::string l1 = std::string(prefix) + " 1 (Ring)";
							std::string l2 = std::string(prefix) + " 2 (Star)";
							std::string l3 = std::string(prefix) + " 3 (Secondary Star)";
							std::string i1 = std::string("##") + idPrefix + "_1";
							std::string i2 = std::string("##") + idPrefix + "_2";
							std::string i3 = std::string("##") + idPrefix + "_3";
							addColorRow(l1.c_str(), i1.c_str(), ps.ring);
							addColorRow(l2.c_str(), i2.c_str(), ps.star1);
							addColorRow(l3.c_str(), i3.c_str(), ps.star2);
						};

						addColorRow(getString("preview_connector_color"), "##preview_conn_col", config.previewConnectorColor);
						ImGui::Separator();
						addParticleGroup("Tap Particle Color",        "p_tap",   config.previewTapParticles);
						ImGui::Separator();
						addParticleGroup("Hold Particle Color",       "p_hold",  config.previewHoldParticles);
						ImGui::Separator();
						addParticleGroup("Left Flick Particle Color", "p_fl",    config.previewFlickLeftParticles);
						ImGui::Separator();
						addParticleGroup("Right Flick Particle Color","p_fr",    config.previewFlickRightParticles);
						ImGui::Separator();
						addParticleGroup("Up Flick Particle Color",   "p_fu",    config.previewFlickUpParticles);
						ImGui::Separator();
						addParticleGroup("Down Flick Particle Color", "p_fd",    config.previewFlickDownParticles);

						UI::endPropertyColumns();
					}

					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem(IMGUI_TITLE("", "key_config")))
				{
					updateKeyConfig(bindings, sizeof(bindings) / sizeof(MultiInputBinding *));
					ImGui::EndTabItem();
				}
			}

			ImGui::EndTabBar();
			ImGui::EndChild();
			ImGui::SetCursorPos(confirmBtnPos);

			if (ImGui::Button("OK", ImVec2(100, UI::btnNormal.y - 5)) ||
				ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				ImGui::CloseCurrentPopup();
			}

			ImGui::EndPopup();
		}

		ImGui::PopStyleVar();
	}

	static std::string getUniqueLayerName(const Score& score, const std::string& name, int excludeIndex = -1)
	{
		std::string uniqueName = name;
		int suffix = 1;
		while (true)
		{
			bool duplicate = false;
			for (int i = 0; i < score.layers.size(); ++i)
			{
				if (i == excludeIndex)
					continue;
				if (score.layers[i].layer_name == uniqueName)
				{
					duplicate = true;
					break;
				}
			}
			if (!duplicate)
				break;

			uniqueName = name + " (" + std::to_string(suffix++) + ")";
		}
		return uniqueName;
	}

	void LayersWindow::update(ScoreContext &context)
	{
		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_LAYER_GROUP, "layers")))
		{
			int movedUpLayerIndex = -1;
			int movedDownLayerIndex = -1;
			int mergedLayerIndex = -1;
			int deletedLayerIndex = -1;
			int toggledLayerIndex = -1;

			ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
			const auto layersButtonHeight = ImGui::GetFrameHeight();
			const auto windowHeight = ImGui::GetContentRegionAvail().y - layersButtonHeight * 2 - ImGui::GetStyle().WindowPadding.y * 2;

			const auto showAllLayers = context.showAllLayers;

			if (showAllLayers)
			{
				ImGui::PushStyleColor(ImGuiCol_Button,
									  ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
									  ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
			}

			if (ImGui::Button(getString("show_all_layers"), ImVec2(-1, layersButtonHeight)))
			{
				context.showAllLayers = !context.showAllLayers;
			}

			if (showAllLayers)
			{
				ImGui::PopStyleColor(2);
			}

			if (ImGui::BeginChild("layers_child_window", ImVec2(-1, windowHeight), true))
			{
				int index = -1;
				for (const auto &layer : context.score.layers)
				{
					++index;
					ImGui::PushID(index);

					const auto isSelected = index == context.selectedLayer;

					if (isSelected)
					{
						ImGui::PushStyleColor(ImGuiCol_Button,
											  ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
											  ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
					}
					if (ImGui::Button(layer.layer_name.c_str(), ImVec2(std::max(40.f, ImGui::GetContentRegionAvail().x - UI::btnSmall.x * 6 - 16.f),
																	   layersButtonHeight)))
					{
						context.selectedLayer = index;
					}

					if (isSelected)
					{
						ImGui::PopStyleColor(2);
					}

					ImGui::SameLine();

					if (UI::transparentButton(layer.hidden ? ICON_FA_EYE_SLASH : ICON_FA_EYE,
											  ImVec2(UI::btnSmall.x, layersButtonHeight), false))
					{
						toggledLayerIndex = index;
					}

					UI::tooltip(layer.hidden ? getString("layer_show") : getString("layer_hide"));

					ImGui::SameLine();
					if (UI::transparentButton(ICON_FA_COG,
											  ImVec2(UI::btnSmall.x, layersButtonHeight), false))
					{
						layerIndex = index;
						layerName = layer.layer_name;
						layerNoteSpeed = layer.note_speed;
						dialogOpen = true;
					}

					UI::tooltip(getString("layer_properties"));

					const auto isFirst = index == 0;
					ImGui::SameLine();
					if (UI::transparentButton(ICON_FA_CHEVRON_UP,
											  ImVec2(UI::btnSmall.x, layersButtonHeight),
											  false,
											  !isFirst))
					{
						movedUpLayerIndex = index;
					}

					UI::tooltip(getString("layer_up"));

					const auto isLast = index == context.score.layers.size() - 1;
					ImGui::SameLine();
					if (UI::transparentButton(ICON_FA_CHEVRON_DOWN,
											  ImVec2(UI::btnSmall.x, layersButtonHeight),
											  false,
											  !isLast))
					{
						movedDownLayerIndex = index;
					}

					UI::tooltip(getString("layer_down"));

					ImGui::SameLine();
					if (UI::transparentButton(ICON_FA_LEVEL_DOWN_ALT,
											  ImVec2(UI::btnSmall.x, layersButtonHeight),
											  false,
											  !isLast))
					{
						mergedLayerIndex = index;
					}

					UI::tooltip(getString("layer_merge"));

					const bool canDeleteLayer = context.score.layers.size() > 1;
					ImGui::SameLine();
					if (UI::transparentButton(ICON_FA_TRASH,
											  ImVec2(UI::btnSmall.x, layersButtonHeight),
											  false,
											  canDeleteLayer))
					{
						deletedLayerIndex = index;
					}

					UI::tooltip(getString("layer_delete"));

					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::Separator();

			if (ImGui::Button(getString("create_layer"), ImVec2(-1, layersButtonHeight)))
			{
				dialogOpen = true;
				layerIndex = -1;
				layerName.clear();
				layerNoteSpeed.clear();
			}

			ImGui::PopStyleColor();

			if (movedUpLayerIndex != -1)
			{
				Score prev = context.score;
				std::swap(context.score.layers[movedUpLayerIndex],
						  context.score.layers[movedUpLayerIndex - 1]);

				for (auto &[id, sc] : context.score.speedChanges)
				{
					if (sc.layer_id == movedUpLayerIndex)
					{
						sc.layer_id = movedUpLayerIndex - 1;
					}
					else if (sc.layer_id == movedUpLayerIndex - 1)
					{
						sc.layer_id = movedUpLayerIndex;
					}
				}

				for (auto &[id, h] : context.score.hiders)
				{
					if (h.layer_id == movedUpLayerIndex)
					{
						h.layer_id = movedUpLayerIndex - 1;
					}
					else if (h.layer_id == movedUpLayerIndex - 1)
					{
						h.layer_id = movedUpLayerIndex;
					}
				}

				for (auto &[id, note] : context.score.notes)
				{
					if (note.layer_id == movedUpLayerIndex)
					{
						note.layer_id = movedUpLayerIndex - 1;
					}
					else if (note.layer_id == movedUpLayerIndex - 1)
					{
						note.layer_id = movedUpLayerIndex;
					}
				}

				context.pushHistory("Move layer up", prev, context.score);
			}

			if (movedDownLayerIndex != -1)
			{
				Score prev = context.score;
				std::swap(context.score.layers[movedDownLayerIndex],
						  context.score.layers[movedDownLayerIndex + 1]);

				for (auto &[id, sc] : context.score.speedChanges)
				{
					if (sc.layer_id == movedDownLayerIndex)
					{
						sc.layer_id = movedDownLayerIndex + 1;
					}
					else if (sc.layer_id == movedDownLayerIndex + 1)
					{
						sc.layer_id = movedDownLayerIndex;
					}
				}

				for (auto &[id, h] : context.score.hiders)
				{
					if (h.layer_id == movedDownLayerIndex)
					{
						h.layer_id = movedDownLayerIndex + 1;
					}
					else if (h.layer_id == movedDownLayerIndex + 1)
					{
						h.layer_id = movedDownLayerIndex;
					}
				}

				for (auto &[id, note] : context.score.notes)
				{
					if (note.layer_id == movedDownLayerIndex)
					{
						note.layer_id = movedDownLayerIndex + 1;
					}
					else if (note.layer_id == movedDownLayerIndex + 1)
					{
						note.layer_id = movedDownLayerIndex;
					}
				}

				context.pushHistory("Move layer down", prev, context.score);
			}

			if (mergedLayerIndex != -1)
			{
				Score prev = context.score;
				for (auto &[id, sc] : context.score.speedChanges)
				{
					if (sc.layer_id == mergedLayerIndex + 1)
					{
						sc.layer_id = mergedLayerIndex;
					}
				}

				for (auto &[id, h] : context.score.hiders)
				{
					if (h.layer_id == mergedLayerIndex + 1)
					{
						h.layer_id = mergedLayerIndex;
					}
				}

				for (auto &[id, note] : context.score.notes)
				{
					if (note.layer_id == mergedLayerIndex + 1)
					{
						note.layer_id = mergedLayerIndex;
					}
				}

				for (auto &[id, sc] : context.score.speedChanges)
				{
					if (sc.layer_id > mergedLayerIndex + 1)
					{
						sc.layer_id--;
					}
				}

				for (auto &[id, h] : context.score.hiders)
				{
					if (h.layer_id > mergedLayerIndex + 1)
					{
						h.layer_id--;
					}
				}

				for (auto &[id, note] : context.score.notes)
				{
					if (note.layer_id > mergedLayerIndex + 1)
					{
						note.layer_id--;
					}
				}

				context.score.layers.erase(context.score.layers.begin() + mergedLayerIndex + 1);

				context.pushHistory("Merge layer", prev, context.score);
			}

			if (deletedLayerIndex != -1 && context.score.layers.size() > 1)
			{
				Score prev = context.score;
				std::unordered_set<int> notesToDelete;
				std::unordered_set<int> speedChangesToDelete;
				std::unordered_set<int> timeSkipsToDelete;
				std::unordered_set<int> hidersToDelete;

				for (const auto &[id, note] : context.score.notes)
				{
					if (note.layer_id == deletedLayerIndex)
					{
						notesToDelete.insert(id);
					}
				}

				for (const auto &[id, sc] : context.score.speedChanges)
				{
					if (sc.layer_id == deletedLayerIndex)
					{
						speedChangesToDelete.insert(id);
					}
				}

				for (const auto &[id, ts] : context.score.timeSkips)
				{
					if (ts.layer_id == deletedLayerIndex)
					{
						timeSkipsToDelete.insert(id);
					}
				}

				for (const auto &[id, h] : context.score.hiders)
				{
					if (h.layer_id == deletedLayerIndex)
					{
						hidersToDelete.insert(id);
					}
				}

				context.deleteSelection(notesToDelete, speedChangesToDelete, timeSkipsToDelete, hidersToDelete, false);
				context.clearSelection();

				for (auto &[id, sc] : context.score.speedChanges)
				{
					if (sc.layer_id > deletedLayerIndex)
					{
						sc.layer_id--;
					}
				}

				for (auto &[id, ts] : context.score.timeSkips)
				{
					if (ts.layer_id > deletedLayerIndex)
					{
						ts.layer_id--;
					}
				}

				for (auto &[id, h] : context.score.hiders)
				{
					if (h.layer_id > deletedLayerIndex)
					{
						h.layer_id--;
					}
				}

				for (auto &[id, note] : context.score.notes)
				{
					if (note.layer_id > deletedLayerIndex)
					{
						note.layer_id--;
					}
				}

				context.score.layers.erase(context.score.layers.begin() + deletedLayerIndex);
				if (context.selectedLayer >= static_cast<int>(context.score.layers.size()))
				{
					context.selectedLayer = static_cast<int>(context.score.layers.size()) - 1;
				}
				else if (context.selectedLayer > deletedLayerIndex)
				{
					context.selectedLayer--;
				}

				context.scoreStats.calculateStats(context.score, context.cursorTick);
				context.pushHistory("Delete layer", prev, context.score);
			}

			int toggledHideLayerIndex = toggledLayerIndex;
			if (toggledHideLayerIndex != -1)
			{
				Score prev = context.score;
				context.score.layers[toggledHideLayerIndex].hidden =
					!context.score.layers[toggledHideLayerIndex].hidden;

				context.pushHistory("Toggle Hide Layer", prev, context.score);
			}
		}

		ImGui::End();

		if (dialogOpen)
		{
			ImGui::OpenPopup(layerIndex >= 0 ? MODAL_TITLE("layer_properties")
							 : MODAL_TITLE("create_layer"));
			dialogOpen = false;
		}

		if (updateCreationDialog(context) == DialogResult::Ok)
		{
			if (layerIndex >= 0)
			{
				context.score.layers[layerIndex].layer_name = getUniqueLayerName(context.score, layerName, layerIndex);
				context.score.layers[layerIndex].note_speed = layerNoteSpeed;
				layerIndex = -1;
			}
			else
			{
				std::string uniqueName = getUniqueLayerName(context.score, layerName);
				context.score.layers.push_back(Layer{
					uniqueName,
					layerNoteSpeed
				});
				layerName.clear();
				layerNoteSpeed.clear();
			}
		}
	}

	DialogResult LayersWindow::updateCreationDialog(ScoreContext &context)
	{
		DialogResult result = DialogResult::None;

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(),
								ImGuiCond_Always,
								ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(500, 420), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);

		if (ImGui::BeginPopupModal(layerIndex >= 0 ? MODAL_TITLE("layer_properties")
								   : MODAL_TITLE("create_layer"),
								   NULL, ImGuiWindowFlags_NoResize))
		{
			ImGui::Text("%s", getString("name"));
			ImGui::SetNextItemWidth(-1);
			if (ImGui::IsWindowAppearing())
			{
				ImGui::SetKeyboardFocusHere();
			}
			bool submittedByEnter = ImGui::InputText("##layer_name", &layerName, ImGuiInputTextFlags_EnterReturnsTrue);



			ImGui::Text("%s", getString("player_speed_override"));
			ImGui::SetNextItemWidth(-1); // Match the dialog width
			if (ImGui::InputText("##layer_note_speed", &layerNoteSpeed))
			{
				Score prev = context.score;

				// Note speed validation

				if (layerNoteSpeed.size() > 4)
				{
					layerNoteSpeed.clear();
				}

				if (std::count(layerNoteSpeed.begin(), layerNoteSpeed.end(), '.') > 1 ||
					layerNoteSpeed == ".")
				{
					layerNoteSpeed.clear();
				}

				if (std::any_of(layerNoteSpeed.begin(), layerNoteSpeed.end(), [](const auto c)
				{
					return !isdigit(c) && c != '.';
				}))
				{
					layerNoteSpeed.clear();
				}

				if (layerNoteSpeed.size())
				{
					const auto numericalNoteSpeed = std::stof(layerNoteSpeed);

					if (numericalNoteSpeed < Layer::MIN_NOTE_SPEED || numericalNoteSpeed > Layer::MAX_NOTE_SPEED)
					{
						layerNoteSpeed.clear();
					}
				}

				context.pushHistory("Change layer note speed", prev, context.score);
			}

			const auto padding = ImGui::GetStyle().WindowPadding;
			const auto spacing = ImGui::GetStyle().ItemSpacing;

			const auto xPos = padding.x;
			const auto yPos = ImGui::GetWindowSize().y - UI::btnSmall.y - 2.f - (padding.y * 2);

			const ImVec2 btnSz{(ImGui::GetContentRegionAvail().x - spacing.x - (padding.x * .5f)) / 2.f,
								ImGui::GetFrameHeight()};
			ImGui::SetCursorPos(ImVec2(xPos, yPos));
			if (ImGui::Button(getString("cancel"), btnSz) ||
				ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				result = DialogResult::Cancel;
				ImGui::CloseCurrentPopup();
			}

			ImGui::SameLine();
			ImGui::PushItemFlag(ImGuiItemFlags_Disabled, !layerName.size() && !layerNoteSpeed.size());
			ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1 - (.5f * (!layerName.size() && !layerNoteSpeed.size())));
			if (ImGui::Button(getString("confirm"), btnSz) ||
				(submittedByEnter && (layerName.size() || layerNoteSpeed.size())))
			{
				result = DialogResult::Ok;
				ImGui::CloseCurrentPopup();
			}

			ImGui::PopItemFlag();
			ImGui::PopStyleVar();
			ImGui::EndPopup();
		}

		return result;
	}

	void WaypointsWindow::update(ScoreContext &context, ScoreEditorTimeline &timeline)
	{
		if (ImGui::Begin(IMGUI_TITLE(ICON_FA_LOCATION_ARROW, "waypoints")))
		{
			ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
			const auto waypointButtonHeight = ImGui::GetFrameHeight();
			const auto windowHeight = ImGui::GetContentRegionAvail().y -
				waypointButtonHeight * 1 -
				ImGui::GetStyle().WindowPadding.y * 2;

			if (ImGui::BeginChild("waypoints_child_window", ImVec2(-1, windowHeight), true))
			{
				int index = -1;
				for (const auto &waypoint : context.score.waypoints)
				{
					++index;
					ImGui::PushID(index);

					if (ImGui::Button(waypoint.waypoint_name.c_str(),
									  ImVec2(ImGui::GetContentRegionAvail().x, waypointButtonHeight)))
					{
						timeline.scrollTimeline(context, waypoint.tick);
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::Separator();

			// Don't allow more than 1 waypoint per tick
			ImGui::BeginDisabled(context.score.waypoints.size() && std::ranges::any_of(context.score.waypoints, [&context](const auto &w)
			{
				return w.tick == context.cursorTick;
			}));
			if (ImGui::Button(getString("create_waypoint"), ImVec2(-1, waypointButtonHeight)))
			{
				// TODO: store the waypoints in a set with a custom comparator instead of sorting the vector after each addition.
				context.score.waypoints.emplace_back(Waypoint{.waypoint_name = "New Waypoint",
															  .tick = context.cursorTick,
															  .waypoint_control_position = {ImGui::GetWindowPos().x, ImGui::GetCursorScreenPos().y - 120}});
				std::ranges::sort(context.score.waypoints, {}, &Waypoint::tick);
				timeline.newWaypointCreated = true;
			}
			ImGui::EndDisabled();

			ImGui::PopStyleColor();
		}

		ImGui::End();
	}

	void OptionsWindow::update(ScoreContext &context, EditArgs &edit)
	{
		constexpr const char* const sfxOptions[]{"Default", "Alternative 2", "Alternative 3", "Alternative 4", "Mute"};
		constexpr const char* const allSfxOptions[]{"Default", "Alternative 2", "Alternative 3", "Alternative 4", "Mute", "Mixed"};

		int allSfx = -1;
		if (config.defaultTapSfx == config.defaultFlickSfx &&
			config.defaultTapSfx == config.defaultHoldStartSfx &&
			config.defaultTapSfx == config.defaultTickSfx &&
			config.defaultTapSfx == config.defaultConnectorSfx)
		{
			allSfx = config.defaultTapSfx;
		}

		UI::beginPropertyColumns("all_options");
		int tempAllSfx = allSfx == -1 ? 5 : allSfx;
		if (UI::addSelectProperty("All SFX", tempAllSfx, allSfxOptions, allSfx == -1 ? 6 : 5))
		{
			config.defaultTapSfx = tempAllSfx;
			config.defaultFlickSfx = tempAllSfx;
			config.defaultHoldStartSfx = tempAllSfx;
			config.defaultTickSfx = tempAllSfx;
			config.defaultConnectorSfx = tempAllSfx;
		}
		UI::endPropertyColumns();

		ImGui::Separator();

		UI::beginPropertyColumns("note_options");

		// Display Tap SFX
		int tapSfx = config.defaultTapSfx;
		if (UI::addSelectProperty("Tap SFX", tapSfx, sfxOptions, arrayLength(sfxOptions)))
		{
			config.defaultTapSfx = tapSfx;
		}

		// Display Flick SFX
		int flickSfx = config.defaultFlickSfx;
		if (UI::addSelectProperty("Flick SFX", flickSfx, sfxOptions, arrayLength(sfxOptions)))
		{
			config.defaultFlickSfx = flickSfx;
		}

		// Display Hold Start SFX
		int holdStartSfx = config.defaultHoldStartSfx;
		if (UI::addSelectProperty("Hold Start SFX", holdStartSfx, sfxOptions, arrayLength(sfxOptions)))
		{
			config.defaultHoldStartSfx = holdStartSfx;
		}

		// Display Tick SFX
		int tickSfx = config.defaultTickSfx;
		if (UI::addSelectProperty("Tick SFX", tickSfx, sfxOptions, arrayLength(sfxOptions)))
		{
			config.defaultTickSfx = tickSfx;
		}

		// Display Connector SFX
		int connectorSfx = config.defaultConnectorSfx;
		if (UI::addSelectProperty("Connector SFX", connectorSfx, sfxOptions, arrayLength(sfxOptions)))
		{
			config.defaultConnectorSfx = connectorSfx;
		}

		UI::endPropertyColumns();
	}
}
