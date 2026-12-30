#include <algorithm>
#include <execution>
#include <string>

#include "Application.h"
#include "ApplicationConfiguration.h"
#include "Colors.h"
#include "Constants.h"
#include "IconsFontAwesome5.h"
#include "ResourceManager.h"
#include "ScoreEditorTimeline.h"
#include "Tempo.h"
#include "UI.h"
#include "Utilities.h"
#include "IO.h"
#include "CopyHistory.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "stb_image_write.h"

namespace MikuMikuWorld
{
	ScoreEditorTimeline::ScoreEditorTimeline(ScoreContext& context,
	                                         std::unique_ptr<Renderer>& renderer)
	    : scoreContext(context), scoreRenderer(renderer)
	{
		framebuffer = std::make_unique<Framebuffer>(1'920, 1'080);
		playbackSpeed = 1.f;

		background.load(config.backgroundImage.empty()
		                    ? (Application::getAppDir() + R"(res\textures\default.png)")
		                    : config.backgroundImage);
		background.setBrightness(.67f);
	}

	float ScoreEditorTimeline::getNoteYPosFromTick(const int tick) const
	{
		return position.y + tickToPosition(tick) - visualOffset + size.y;
	}

	int ScoreEditorTimeline::positionToTick(const double pos) const
	{
		float time = pos / (960.0f * UNIT_HEIGHT * zoom);
		return accumulateTicks(time, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
	}

	static float getTimeSkipBeatOffset(const Score &score, int layer_id, int tick)
	{
		float totalBeats = 0.0f;
		for (const auto &[id, ts] : score.timeSkips)
		{
			if (ts.layer_id == layer_id && ts.tick <= tick)
			{
				totalBeats += ts.skip;
			}
		}
		return totalBeats;
	}

	float ScoreEditorTimeline::tickToPosition(const int tick) const
	{
		float time = accumulateDuration(tick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
		return time * 960.0f * UNIT_HEIGHT * zoom;
	}

	float ScoreEditorTimeline::positionToLane(const float pos) const
	{
		return (pos - laneOffset) / laneWidth;
	}

	float ScoreEditorTimeline::laneToPosition(const float lane) const
	{
		return laneOffset + (lane * laneWidth);
	}

	constexpr float ScoreEditorTimeline::getTimelineStartX() const
	{
		return position.x + laneOffset - (2 * laneWidth);
	}

	constexpr float ScoreEditorTimeline::getTimelineEndX() const
	{
		return getTimelineStartX() + (laneWidth * (NUM_LANES + 4));
	}

	constexpr float ScoreEditorTimeline::getTimelineStartX(const Score& score) const
	{
		return getTimelineStartX() - (laneWidth * score.metadata.laneExtension);
	}

	constexpr float ScoreEditorTimeline::getTimelineEndX(const Score& score) const
	{
		return getTimelineEndX() + (laneWidth * score.metadata.laneExtension);
	}

	bool ScoreEditorTimeline::isNoteVisible(const Note& note, const int offsetTicks) const
	{
		const auto y = getNoteYPosFromTick(note.tick + offsetTicks);
		if (y < 0 || y > size.y + position.y + 100)
			return false;

		const float minLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
		const float maxLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;
		if (note.lane < minLane || note.lane > maxLane)
			return false;

		return true;
	}

	float ScoreEditorTimeline::getZoom() const { return zoom; }

	void ScoreEditorTimeline::setZoom(const float value)
	{
		float anchorScreenY = position.y + (size.y * 0.5f);
		if (mouseInTimeline)
		{
			anchorScreenY = ImGui::GetIO().MousePos.y;
		}

		float w = position.y + offset - anchorScreenY;
		float newZoom = std::clamp(value, MIN_ZOOM, MAX_ZOOM);

		if (zoom > 0.0f)
		{
			offset += w * ((newZoom / zoom) - 1.0f);
		}

		zoom = newZoom;
		visualOffset = offset = std::max(offset, minOffset);
	}

	int ScoreEditorTimeline::getDivision() const { return division; }

	void ScoreEditorTimeline::setDivision(const int div) { division = std::clamp(div, 4, 1920); }

	SnapMode ScoreEditorTimeline::getSnapMode() const { return snapMode; }

	void ScoreEditorTimeline::setSnapMode(const SnapMode sm) { snapMode = sm; }

	int ScoreEditorTimeline::snapTickFromPos(const double posY) const
	{
		return snapTick(positionToTick(posY), division);
	}

	int ScoreEditorTimeline::laneFromCenterPosition(const Score& score, const int lane,
	                                                const int width)
	{
		return std::clamp(lane - (width / 2), MIN_LANE - 2 - score.metadata.laneExtension,
		                  MAX_LANE + 2 - width + 1 + score.metadata.laneExtension);
	}

	int ScoreEditorTimeline::speedChangeLaneFromCenterPosition(const Score& score, const int lane,
	                                                          const int width)
	{
		return std::clamp(lane - (width / 2), MIN_LANE - 2 - score.metadata.laneExtension,
		                  MAX_LANE + 2 - width + 1 + score.metadata.laneExtension);
	}

	void ScoreEditorTimeline::focusCursor(const ScoreContext& context, const Direction direction)
	{
		const auto cursorY = tickToPosition(context.cursorTick);
		if (direction == Direction::Down)
		{
			const auto timelineOffset = size.y * (1.0f - config.cursorPositionThreshold);
			if (cursorY <= offset - timelineOffset)
			{
				offset = cursorY + timelineOffset;
			}
		}
		else
		{
			const auto timelineOffset = size.y * config.cursorPositionThreshold;
			if (cursorY >= offset - timelineOffset)
			{
				offset = cursorY + timelineOffset;
			}
		}
	}

	void ScoreEditorTimeline::updateScrollbar()
	{
		const auto drawList = ImGui::GetWindowDrawList();

		if (!drawList)
		{
			return;
		}

		const auto scrollbarWidth = ImGui::GetStyle().ScrollbarSize;
		const auto paddingY = 30.0f;
		const auto windowEndTop = ImGui::GetWindowPos() +
		                          ImVec2{ ImGui::GetWindowSize().x - scrollbarWidth - 4, paddingY };
		const auto windowEndBottom =
		    windowEndTop +
		    ImVec2{ scrollbarWidth + 2,
			        ImGui::GetWindowSize().y - (paddingY * 1.3f) - UI::toolbarBtnSize.y - 5 };

		// Calculate handle height
		const auto heightRatio = size.y / ((maxOffset - minOffset) * zoom);
		const auto handleHeight =
		    std::max(20.0f, ((windowEndBottom.y - windowEndTop.y) * heightRatio) + 30.0f);
		const auto scrollHeight = windowEndBottom.y - windowEndTop.y - handleHeight;

		// Calculate handle position
		const auto currentOffset = offset - minOffset;
		auto positionRatio = std::min(1.0f, currentOffset / ((maxOffset * zoom) - minOffset));
		auto handlePosition = windowEndBottom.y - (scrollHeight * positionRatio) - handleHeight;

		// Make handle slightly narrower than the background
		const auto scrollHandleMin = ImVec2{ windowEndTop.x + 2, handlePosition };
		const auto scrollHandleMax =
		    ImVec2{ windowEndTop.x + scrollbarWidth - 2, handlePosition + handleHeight };

		// Handle "button"
		ImGuiCol handleColor = ImGuiCol_ScrollbarGrab;
		ImGui::SetCursorScreenPos(scrollHandleMin);
		ImGui::InvisibleButton("##scroll_handle", ImVec2{ scrollbarWidth, handleHeight });
		if (ImGui::IsItemHovered())
		{
			handleColor = ImGuiCol_ScrollbarGrabHovered;
		}

		if (ImGui::IsItemActivated())
		{
			scrollStartY = ImGui::GetMousePos().y;
		}

		if (ImGui::IsItemActive())
		{
			handleColor = ImGuiCol_ScrollbarGrabActive;
			const float dragDeltaY = scrollStartY - ImGui::GetMousePos().y;
			if (abs(dragDeltaY) > 0)
			{
				// convert handle position to timeline offset
				handlePosition -= dragDeltaY;
				positionRatio =
				    std::min(1.0f, 1 - ((handlePosition - windowEndTop.y) / scrollHeight));
				const float newOffset = ((maxOffset * zoom) - minOffset) * positionRatio;

				offset = newOffset + minOffset;
				scrollStartY = ImGui::GetMousePos().y;
			}
		}

		if (!ImGui::IsItemActive() && positionRatio >= 0.92f)
		{
			maxOffset += 2000;
		}

		ImGui::SetCursorScreenPos(windowEndTop);
		ImGui::InvisibleButton("##scroll_background",
		                       ImVec2{ scrollbarWidth, scrollHeight + handleHeight },
		                       ImGuiTreeNodeFlags_AllowOverlap);
		if (ImGui::IsItemActivated())
		{
			const auto yPos = std::clamp(ImGui::GetMousePos().y, windowEndTop.y,
			                             windowEndBottom.y - handleHeight);

			// Convert handle position to timeline offset
			positionRatio = std::clamp(1 - ((yPos - windowEndTop.y)) / scrollHeight, 0.0f, 1.0f);
			const auto newOffset = ((maxOffset * zoom) - minOffset) * positionRatio;

			offset = newOffset + minOffset;
		}

		const auto scrollBgColor =
		    ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_ScrollbarBg));
		const auto scrollHandleColor =
		    ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(handleColor));
		drawList->AddRectFilled(windowEndTop, windowEndBottom, scrollBgColor, 0);
		drawList->AddRectFilled(scrollHandleMin, scrollHandleMax, scrollHandleColor,
		                        ImGui::GetStyle().ScrollbarRounding, ImDrawFlags_RoundCornersAll);
	}

	void ScoreEditorTimeline::calculateMaxOffsetFromScore(const Score& score)
	{
		int maxTick = 0;
		for (const auto& [id, note] : score.notes)
		{
			maxTick = std::max(maxTick, note.tick);
		}
		for (const auto& tempo : score.tempoChanges)
		{
			maxTick = std::max(maxTick, tempo.tick);
		}
		for (const auto& [tick, ts] : score.timeSignatures)
		{
			maxTick = std::max(maxTick, tick);
		}
		for (const auto& [id, sc] : score.speedChanges)
		{
			maxTick = std::max(maxTick, sc.tick);
		}
		for (const auto& [id, ts] : score.timeSkips)
		{
			maxTick = std::max(maxTick, ts.tick);
		}
		for (const auto& [id, h] : score.hiders)
		{
			maxTick = std::max(maxTick, h.tick);
		}
		for (const auto& w : score.waypoints)
		{
			maxTick = std::max(maxTick, w.tick);
		}

		float chartMaxOffset = (tickToPosition(maxTick) / zoom);
		float musicMaxOffset = 0.0f;
		if (scoreContext.audio.isMusicInitialized())
		{
			float musicEndTime = scoreContext.audio.getMusicEndTime();
			if (musicEndTime > 0.0f)
			{
				musicMaxOffset = musicEndTime * 960.0f * UNIT_HEIGHT;
			}
		}

		float targetOffset = std::max(chartMaxOffset, musicMaxOffset) + 1000.0f;

		// Current offset may be greater than calculated offset from score / music
		maxOffset = std::max({ offset / zoom, targetOffset, 10000.0f });
	}

	void ScoreEditorTimeline::updateScrollingPosition()
	{
		if (config.useSmoothScrolling)
		{
			const auto scrollAmount = offset - visualOffset;
			auto remainingScroll = abs(scrollAmount);
			const auto delta =
			    scrollAmount / (config.smoothScrollingTime / (ImGui::GetIO().DeltaTime * 1000));

			visualOffset += std::min(remainingScroll, delta);
			remainingScroll = std::max(0.0f, remainingScroll - abs(delta));
		}
		else
		{
			visualOffset = offset;
		}
	}

	void ScoreEditorTimeline::contextMenu()
	{
		// The BeginPopupContextWindow function displays the context menu on right click *release*
		if (ImGui::BeginPopupContextWindow(IMGUI_TITLE(ICON_FA_MUSIC, "notes_timeline")))
		{
			bool hasSelection = !scoreContext.selectedNotes.empty() || !scoreContext.selectedSpeedChanges.empty() || !scoreContext.selectedTimeSkips.empty() || !scoreContext.selectedHiders.empty();

			bool canEstimateBpm = false;
			if (scoreContext.selectedNotes.size() == 2 && scoreContext.selectedSpeedChanges.empty() && scoreContext.selectedTimeSkips.empty() && scoreContext.selectedHiders.empty())
			{
				auto it = scoreContext.selectedNotes.begin();
				int id1 = *it++;
				int id2 = *it;
				if (scoreContext.score.notes.contains(id1) && scoreContext.score.notes.contains(id2))
				{
					const Note& n1 = scoreContext.score.notes.at(id1);
					const Note& n2 = scoreContext.score.notes.at(id2);
					if (n1.tick != n2.tick)
					{
						canEstimateBpm = true;
					}
				}
			}

			if (ImGui::MenuItem(getString("delete"), ToShortcutString(config.input.deleteSelection),
			                    false, hasSelection))
			{
				scoreContext.deleteSelection(scoreContext.selectedNotes,
				                             scoreContext.selectedSpeedChanges,
				                             scoreContext.selectedTimeSkips,
				                             scoreContext.selectedHiders);
			}

			ImGui::Separator();

			if (ImGui::MenuItem(getString("cut"), ToShortcutString(config.input.cutSelection),
			                    false, hasSelection))
			{
				scoreContext.cutSelection();
			}

			if (ImGui::MenuItem(getString("copy"), ToShortcutString(config.input.copySelection),
			                    false, hasSelection))
			{
				scoreContext.copySelection();
			}

			if (ImGui::MenuItem(getString("paste"), ToShortcutString(config.input.paste), false,
			                    scoreContext.copyOrCutSelected))
			{
				scoreContext.paste(false);
			}

			if (ImGui::MenuItem(getString("flip_paste"), ToShortcutString(config.input.flipPaste),
			                    false, scoreContext.copyOrCutSelected))
			{
				scoreContext.paste(true);
			}

			if (ImGui::MenuItem(getString("duplicate"), ToShortcutString(config.input.duplicate),
			                    false, hasSelection))
			{
				scoreContext.duplicateSelection(false);
			}

			if (ImGui::MenuItem(getString("flip_duplicate"),
			                    ToShortcutString(config.input.flipDuplicate), false,
			                    hasSelection))
			{
				scoreContext.duplicateSelection(true);
			}

			if (ImGui::MenuItem(getString("flip"), ToShortcutString(config.input.flip), false,
			                    hasSelection))
			{
				scoreContext.flipSelection();
			}

			if (ImGui::MenuItem(getString("mirror"), ToShortcutString(config.input.mirror), false,
			                    hasSelection))
			{
				scoreContext.mirrorSelection();
			}

			if (ImGui::MenuItem(getString("clamp"), ToShortcutString(config.input.clamp), false,
			                    hasSelection))
			{
				scoreContext.clampSelection();
			}

			if (ImGui::MenuItem(getString("spread"), ToShortcutString(config.input.spread), false,
			                    hasSelection))
			{
				scoreContext.spreadSelection();
			}

			if (ImGui::MenuItem(getString("align"), ToShortcutString(config.input.align), false,
			                    scoreContext.selectionCanAlign()))
			{
				scoreContext.alignSelection();
			}

			if (ImGui::MenuItem(getString("quantize"), ToShortcutString(config.input.quantize), false,
			                    hasSelection))
			{
				quantizeSelection();
			}

			ImGui::Separator();

			if (ImGui::BeginMenu(getString("layer"), scoreContext.selectedNotes.size() + scoreContext.selectedSpeedChanges.size() + scoreContext.selectedTimeSkips.size() + scoreContext.selectedHiders.size()))
			{
				for (int i = 0; i < scoreContext.score.layers.size(); ++i)
				{
					if (ImGui::MenuItem(scoreContext.score.layers[i].layer_name.c_str()))
					{
						scoreContext.setLayer(i);
					}
				}
				ImGui::EndMenu();
			}

			if (ImGui::MenuItem(getString("group"), ToShortcutString(config.input.group), false,
			                    scoreContext.selectionCanGroup()))
			{
				scoreContext.groupSelection();
			}

			if (ImGui::MenuItem(getString("ungroup"), ToShortcutString(config.input.ungroup), false,
			                    scoreContext.selectionCanUngroup()))
			{
				scoreContext.ungroupSelection();
			}

			ImGui::Separator();

			if (ImGui::MenuItem(getString("double_bpm"), NULL, false, hasRightClickedBPM))
			{
				scoreContext.doubleBPM(rightClickedTempoTick);
			}

			if (ImGui::MenuItem(getString("halve_bpm"), NULL, false, hasRightClickedBPM))
			{
				scoreContext.halveBPM(rightClickedTempoTick);
			}

			ImGui::Separator();

			int nonSublayerCount = 0;
			for (int id : scoreContext.selectedNotes)
			{
				if (scoreContext.score.notes.at(id).sublayer_id == 0)
					nonSublayerCount++;
			}
			for (int id : scoreContext.selectedSpeedChanges)
			{
				if (scoreContext.score.speedChanges.at(id).sublayer_id == 0)
					nonSublayerCount++;
			}
			for (int id : scoreContext.selectedTimeSkips)
			{
				if (scoreContext.score.timeSkips.at(id).sublayer_id == 0)
					nonSublayerCount++;
			}
			const auto canShrink = nonSublayerCount >= 2;
			if (ImGui::MenuItem(getString("shrink_up"), NULL, false, canShrink))
			{
				scoreContext.shrinkSelection(Direction::Up);
			}

			if (ImGui::MenuItem(getString("shrink_down"), NULL, false, canShrink))
			{
				scoreContext.shrinkSelection(Direction::Down);
			}

			ImGui::Separator();

			if (ImGui::MenuItem(getString("connect_holds"), NULL, false,
			                    scoreContext.selectionCanConnect()))
			{
				scoreContext.connectHoldsInSelection();
			}

			if (ImGui::MenuItem(getString("split_hold"), NULL, false,
			                    scoreContext.selectionHasStep() &&
			                        scoreContext.selectedNotes.size() == 1))
			{
				scoreContext.splitHoldInSelection();
			}

			int selectedMidNum = 0;
			int selectedStartNum = 0;
			for (const auto& noteId : scoreContext.selectedNotes)
			{
				const auto note = scoreContext.score.notes.at(noteId);
				if (note.isHoldStart(scoreContext.score.holdNotes))
				{
					selectedStartNum += 1;
				}
				else if (note.isHold(scoreContext.score.holdNotes) &&
				         !note.isHoldEnd(scoreContext.score.holdNotes))
				{
					selectedMidNum += 1;
				}
			}
			int selectedTickNum = selectedMidNum + selectedStartNum;

			if (ImGui::MenuItem(getString("repeat_hold_mids"), NULL, false,
			                    selectedTickNum >= 3 and selectedStartNum < 2))
			{
				scoreContext.repeatMidsInSelection(scoreContext);
			}

			ImGui::Separator();

			if (ImGui::MenuItem(getString("estimate_bpm"), NULL, false, canEstimateBpm))
			{
				openEstimateBpmDialog();
			}

			ImGui::EndPopup();
		}
	}

	void ScoreEditorTimeline::openEstimateBpmDialog()
	{
		if (scoreContext.selectedNotes.size() != 2 || !scoreContext.selectedSpeedChanges.empty() || !scoreContext.selectedTimeSkips.empty() || !scoreContext.selectedHiders.empty())
			return;

		auto it = scoreContext.selectedNotes.begin();
		int id1 = *it++;
		int id2 = *it;
		if (!scoreContext.score.notes.contains(id1) || !scoreContext.score.notes.contains(id2))
			return;

		const Note& n1 = scoreContext.score.notes.at(id1);
		const Note& n2 = scoreContext.score.notes.at(id2);
		if (n1.tick == n2.tick)
			return;

		estimateBpmStartTick = std::min(n1.tick, n2.tick);
		estimateBpmEndTick = std::max(n1.tick, n2.tick);

		const float t1 = accumulateDuration(estimateBpmStartTick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
		const float t2 = accumulateDuration(estimateBpmEndTick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
		estimateBpmDuration = t2 - t1;

		const Tempo t1Tempo = getTempoAt(estimateBpmStartTick, scoreContext.score.tempoChanges);
		const Tempo t2Tempo = getTempoAt(estimateBpmEndTick, scoreContext.score.tempoChanges);
		estimateBpmOriginalEndBpm = t2Tempo.bpm;

		if (estimateBpmDuration > 0.0f)
		{
			estimateBpmBeats = std::max(1, static_cast<int>(std::round(estimateBpmDuration * t1Tempo.bpm / 60.0f)));
		}
		else
		{
			estimateBpmBeats = std::max(1, static_cast<int>(std::round(static_cast<float>(estimateBpmEndTick - estimateBpmStartTick) / static_cast<float>(TICKS_PER_BEAT))));
		}

		estimateBpmDialogOpen = true;
	}

	void ScoreEditorTimeline::updateEstimateBpmDialog()
	{
		if (estimateBpmDialogOpen)
		{
			ImGui::OpenPopup(MODAL_TITLE("estimate_bpm"));
			estimateBpmDialogOpen = false;
		}

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(450, 260), ImGuiCond_Always);
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		if (ImGui::BeginPopupModal(MODAL_TITLE("estimate_bpm"), NULL, ImGuiWindowFlags_NoResize))
		{
			ImVec2 padding = ImGui::GetStyle().WindowPadding;
			ImVec2 spacing = ImGui::GetStyle().ItemSpacing;

			ImGui::Text("%s", getString("beats"));
			ImGui::SetNextItemWidth(-1);
			if (ImGui::InputInt("##estimate_bpm_beats", &estimateBpmBeats, 1, 4))
			{
				if (estimateBpmBeats < 1)
					estimateBpmBeats = 1;
			}

			float theoreticalBpm = 0.0f;
			if (estimateBpmDuration > 0.0f)
			{
				theoreticalBpm = (static_cast<float>(estimateBpmBeats) * 60.0f) / estimateBpmDuration;
			}

			ImGui::Spacing();
			ImGui::Text("%s", getString("theoretical_bpm"));
			ImGui::SetNextItemWidth(-1);
			ImGui::BeginDisabled(true);
			ImGui::InputFloat("##estimate_bpm_theoretical", &theoreticalBpm, 0.0f, 0.0f, "%.3f");
			ImGui::EndDisabled();

			float btnsHeight = ImGui::GetFrameHeight();
			float xPos = padding.x;
			float yPos = ImGui::GetWindowSize().y - btnsHeight - padding.y;
			ImGui::SetCursorPos(ImVec2(xPos, yPos));

			ImVec2 btnSz{(ImGui::GetContentRegionAvail().x - spacing.x) / 2.0f, btnsHeight};

			if (ImGui::Button(getString("cancel"), btnSz) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				ImGui::CloseCurrentPopup();
			}

			ImGui::SameLine();
			const bool canConfirm = estimateBpmDuration > 0.0f && estimateBpmBeats >= 1;
			if (!canConfirm)
			{
				ImGui::BeginDisabled(true);
			}

			if (ImGui::Button(getString("confirm"), btnSz) || (canConfirm && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))))
			{
				scoreContext.estimateBPM(estimateBpmStartTick, estimateBpmEndTick, estimateBpmBeats,
				                         theoreticalBpm, estimateBpmOriginalEndBpm, division);
				ImGui::CloseCurrentPopup();
			}

			if (!canConfirm)
			{
				ImGui::EndDisabled();
			}

			ImGui::EndPopup();
		}
	}

	void ScoreEditorTimeline::updateHolds()
	{
		const auto holds = scoreContext.getHoldsFromSelection();
		for (const auto id : holds)
		{
			scoreContext.normalizeHold(id);
			skipUpdateAfterSortingSteps = true;
		}
	}

	void ScoreEditorTimeline::handleKeyboardShortcuts()
	{
		if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
			return;

		const bool mouseReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left);

		// Helper to check if a binding is triggered
		// For hold keys: triggers when the mouse is released while the key is held down
		auto isTriggered = [mouseReleased](const MultiInputBinding& binding, bool isHoldKey)
		{
			if (isHoldKey)
			{
				if (mouseReleased)
					return ImGui::IsAnyDown(binding);
				return false;
			}

			return ImGui::IsAnyPressed(binding);
		};

		bool previousComment = isTriggered(config.input.previousComment, false);
		bool nextComment = isTriggered(config.input.nextComment, false);

		if (previousComment || nextComment)
		{
			int closestTick = -1;
			int minDiff = INT_MAX;
			int targetDiffDir = nextComment ? 1 : -1;

			for (const auto& [id, n] : scoreContext.score.notes)
			{
				if (n.marker > 0)
				{
					int diff = n.tick - scoreContext.cursorTick;
					if ((targetDiffDir > 0 && diff > 0) || (targetDiffDir < 0 && diff < 0))
					{
						if (std::abs(diff) < minDiff)
						{
							minDiff = std::abs(diff);
							closestTick = n.tick;
						}
					}
				}
			}

			if (closestTick != -1)
			{
				scoreContext.cursorTick = closestTick;
				float yPos = tickToPosition(closestTick);
				offset = yPos + size.y * 0.25f;
			}
		}

		int effectiveHoveredNoteID = dragBoxReleased ? -1 : hoveredNoteID;
		if (effectiveHoveredNoteID == -1 && scoreContext.selectedNotes.empty() &&
		    scoreContext.selectedSpeedChanges.empty() && scoreContext.selectedTimeSkips.empty() &&
		    scoreContext.selectedHiders.empty())
		{
			return;
		}

		Score prev = scoreContext.score;
		auto edited = false;

		bool resetProps = isTriggered(config.input.resetNoteProps, true);
		bool resetNoteSfx = isTriggered(config.input.resetNoteSfx, true);
		bool makeFlickLeft = isTriggered(config.input.makeFlickLeft, true);
		bool makeFlickRight = isTriggered(config.input.makeFlickRight, true);
		bool makeFlickUp = isTriggered(config.input.makeFlickUp, true);
		bool makeFlickDown = isTriggered(config.input.makeFlickDown, true);
		bool shortenPerfect = isTriggered(config.input.shortenToPerfectWindow, true);
		bool shortenGreat = isTriggered(config.input.shortenToGreatWindow, true);
		bool shortenGood = isTriggered(config.input.shortenToGoodWindow, true);
		bool makeHidden = isTriggered(config.input.makeHoldNoteHidden, true);
		bool makeSkip = isTriggered(config.input.makeMidSkipped, true);
		bool makeSfxAlt2 = isTriggered(config.input.makeSfxAlt2, true);
		bool makeSfxAlt3 = isTriggered(config.input.makeSfxAlt3, true);
		bool makeSfxAlt4 = isTriggered(config.input.makeSfxAlt4, true);
		bool makeSfxMute = isTriggered(config.input.makeSfxMute, true);
		bool makeConnSfxMute = isTriggered(config.input.makeConnSfxMute, true);
		bool makeConnSfxAlt2 = isTriggered(config.input.makeConnSfxAlt2, true);
		bool makeConnSfxAlt3 = isTriggered(config.input.makeConnSfxAlt3, true);
		bool makeConnSfxAlt4 = isTriggered(config.input.makeConnSfxAlt4, true);

		bool markNote = isTriggered(config.input.markNote, true);
		bool clearNoteMarker = isTriggered(config.input.clearNoteMarker, true);
		bool toggleInterpolation = isTriggered(config.input.speedChangeEnableEasing, true);
		bool toggleConnector = isTriggered(config.input.makeHiderConnector, true);

		// Speed change and Time skip reset
		if (resetProps)
		{
			for (const auto id : scoreContext.selectedSpeedChanges)
			{
				const auto scIt = scoreContext.score.speedChanges.find(id);
				if (scIt == scoreContext.score.speedChanges.end())
					continue;
				auto& speedChange = scIt->second;
				if (speedChange.speedAddition || speedChange.interpolation)
				{
					speedChange.speedAddition = false;
					speedChange.interpolation = false;
					edited = true;
				}
			}
			for (const auto id : scoreContext.selectedTimeSkips)
			{
				const auto tsIt = scoreContext.score.timeSkips.find(id);
				if (tsIt == scoreContext.score.timeSkips.end())
					continue;
				auto& timeSkip = tsIt->second;
				if (timeSkip.speedProduct || timeSkip.late)
				{
					timeSkip.speedProduct = false;
					timeSkip.late = false;
					edited = true;
				}
			}
		}

		if (!insertingHold && (effectiveHoveredNoteID >= 0 || !scoreContext.selectedNotes.empty()))
		{
			// If multiple notes are selected but the modifier is pressed while hovering one, apply
			// the modifier to the hovered note
			const auto concernedNotes = (effectiveHoveredNoteID >= 0)
				? std::initializer_list{ effectiveHoveredNoteID }
				: scoreContext.selectedNotes;

			// If the insert hold tool is selected and a modifier is pressed while above the hold
			// start, no longer apply the modifier to the hold end
			const auto lastUserChange = scoreContext.getLastUserChange();

			for (const auto noteID : concernedNotes)
			{
				auto& currentNote = scoreContext.score.notes[noteID];
				auto& concernedNote = currentNote.isHoldStart(scoreContext.score.holdNotes) &&
				                              currentMode == TimelineMode::InsertHoldStart &&
				                              lastUserChange == "Insert hold"
				                          ? scoreContext.score.notes.at(
				                                scoreContext.score.holdNotes[noteID].hold_end.ID)
				                          : currentNote;

				if (makeFlickLeft)
				{
					if (concernedNote.getStepType() == HoldStepType::Hidden)
					{
						concernedNote.setHoldType(scoreContext.score.holdNotes,
						                          HoldStepType::Normal);
						concernedNote.setStepType(HoldStepType::Normal);
						edited = true;
					}
					if (concernedNote.getType() != NoteType::FlickLeft)
					{
						concernedNote.setType(NoteType::FlickLeft);
						edited = true;
					}
				}

				if (makeFlickRight)
				{
					if (concernedNote.getStepType() == HoldStepType::Hidden)
					{
						concernedNote.setHoldType(scoreContext.score.holdNotes,
						                          HoldStepType::Normal);
						concernedNote.setStepType(HoldStepType::Normal);
						edited = true;
					}
					if (concernedNote.getType() != NoteType::FlickRight)
					{
						concernedNote.setType(NoteType::FlickRight);
						edited = true;
					}
				}

				if (makeFlickUp)
				{
					if (concernedNote.getStepType() == HoldStepType::Hidden)
					{
						concernedNote.setHoldType(scoreContext.score.holdNotes,
						                          HoldStepType::Normal);
						concernedNote.setStepType(HoldStepType::Normal);
						edited = true;
					}
					if (concernedNote.getType() != NoteType::FlickUp)
					{
						concernedNote.setType(NoteType::FlickUp);
						edited = true;
					}
				}

				if (makeFlickDown)
				{
					if (concernedNote.getStepType() == HoldStepType::Hidden)
					{
						concernedNote.setHoldType(scoreContext.score.holdNotes,
						                          HoldStepType::Normal);
						concernedNote.setStepType(HoldStepType::Normal);
						edited = true;
					}
					if (concernedNote.getType() != NoteType::FlickDown)
					{
						concernedNote.setType(NoteType::FlickDown);
						edited = true;
					}
				}

				if (shortenPerfect)
				{
					if (concernedNote.getStepType() != HoldStepType::Hidden)
					{
						if (concernedNote.earlyWindowShortenType != ShortenToWindowType::Perfect)
						{
							concernedNote.earlyWindowShortenType = ShortenToWindowType::Perfect;
							edited = true;
						}
					}
				}

				if (shortenGreat)
				{
					if (concernedNote.getStepType() != HoldStepType::Hidden)
					{
						if (concernedNote.earlyWindowShortenType != ShortenToWindowType::Great)
						{
							concernedNote.earlyWindowShortenType = ShortenToWindowType::Great;
							edited = true;
						}
					}
				}

				if (shortenGood)
				{
					if (!((concernedNote.isHoldMid(scoreContext.score.holdNotes) &&
					       !concernedNote.isFlick()) ||
					      concernedNote.isHoldEnd(scoreContext.score.holdNotes) &&
					          !concernedNote.isFlick()) &&
					    concernedNote.getStepType() != HoldStepType::Hidden)
					{
						if (concernedNote.earlyWindowShortenType != ShortenToWindowType::Good)
						{
							concernedNote.earlyWindowShortenType = ShortenToWindowType::Good;
							edited = true;
						}
					}
				}

				if (makeHidden)
				{
					if (concernedNote.isHold(scoreContext.score.holdNotes))
					{
						if (concernedNote.getStepType() != HoldStepType::Hidden)
						{
							if (concernedNote.isFlick())
							{
								concernedNote.flick = FlickType::None;
								concernedNote.setType(
								    concernedNote.isHoldStart(scoreContext.score.holdNotes)
								        ? NoteType::HoldStart
								    : concernedNote.isHoldEnd(scoreContext.score.holdNotes)
								        ? NoteType::HoldEnd
								        : NoteType::HoldMid);
							}
							concernedNote.setHoldType(scoreContext.score.holdNotes,
							                          HoldStepType::Hidden);
							concernedNote.setStepType(HoldStepType::Hidden);
							// Clear SFX when hiding (hidden notes don't play sounds)
							// but preserve connectorSfx on hold starts
							concernedNote.customSoundEffect = CustomSoundEffect::Default;
							concernedNote.earlyWindowShortenType = ShortenToWindowType::None;
							edited = true;
						}
					}
				}

				if (makeSkip) // Hold starts and ends cannot be skipped
				{
					if (concernedNote.isHold(scoreContext.score.holdNotes) &&
					    !concernedNote.isHoldStart(scoreContext.score.holdNotes) &&
					    !concernedNote.isHoldEnd(scoreContext.score.holdNotes))
					{
						if (concernedNote.getStepType() != HoldStepType::Skip)
						{
							concernedNote.setHoldType(scoreContext.score.holdNotes, HoldStepType::Skip);
							concernedNote.setStepType(HoldStepType::Skip);
							edited = true;
						}
					}
				}

				// Note reset
				if (resetProps)
				{
					if (!concernedNote.hasLine)
					{
						concernedNote.hasLine = true;
						edited = true;
					}

					if (concernedNote.earlyWindowShortenType != ShortenToWindowType::None)
					{
						concernedNote.earlyWindowShortenType = ShortenToWindowType::None;
						edited = true;
					}

					if (concernedNote.isHold(scoreContext.score.holdNotes))
					{
						// Hold note
						if (concernedNote.getStepType() != HoldStepType::Normal)
						{
							concernedNote.setHoldType(scoreContext.score.holdNotes,
							                          HoldStepType::Normal);
							concernedNote.setStepType(HoldStepType::Normal);
							edited = true;
						}
					}

					if (concernedNote.isFlick())
					{
						// Flick
						if (concernedNote.isHold(scoreContext.score.holdNotes))
						{
							if (concernedNote.isHoldStart(scoreContext.score.holdNotes))
							{
								// Hold start flick
								concernedNote.setType(NoteType::HoldStart);
							}
							else if (concernedNote.isHoldEnd(scoreContext.score.holdNotes))
							{
								// Hold end flick
								concernedNote.setType(NoteType::HoldEnd);
							}
							else
							{
								// Hold mid (step) flick
								concernedNote.setType(NoteType::HoldMid);
								concernedNote.setHoldType(scoreContext.score.holdNotes,
								                          HoldStepType::Normal);
								concernedNote.setStepType(HoldStepType::Normal);
							}
						}
						else
						{
							// Standalone flick
							concernedNote.setType(NoteType::Tap);
						}
						edited = true;
					}
				}

				if (resetNoteSfx)
				{
					// Apply default customSoundEffect based on the note type
					CustomSoundEffect targetSfx = CustomSoundEffect::Default;
					if (concernedNote.isFlick())
					{
						targetSfx = (CustomSoundEffect)config.defaultFlickSfx;
					}
					else if (concernedNote.getType() == NoteType::Tap)
					{
						targetSfx = (CustomSoundEffect)config.defaultTapSfx;
					}
					else if (concernedNote.getType() == NoteType::HoldStart)
					{
						targetSfx = (CustomSoundEffect)config.defaultHoldStartSfx;
					}
					else if (concernedNote.getType() == NoteType::HoldMid || concernedNote.getType() == NoteType::HoldEnd)
					{
						targetSfx = (CustomSoundEffect)config.defaultTickSfx;
					}

					if (concernedNote.customSoundEffect != targetSfx)
					{
						concernedNote.customSoundEffect = targetSfx;
						edited = true;
					}

					// Apply default connectorSfx if it is a hold note
					if (concernedNote.isHold(scoreContext.score.holdNotes))
					{
						CustomSoundEffect targetConnSfx = (CustomSoundEffect)config.defaultConnectorSfx;
						if (concernedNote.connectorSfx != targetConnSfx)
						{
							concernedNote.connectorSfx = targetConnSfx;
							edited = true;
						}
					}
				}

				// Sound effects modifiers
				if (makeSfxAlt2)
				{
					if (concernedNote.getStepType() != HoldStepType::Hidden &&
					    concernedNote.customSoundEffect != CustomSoundEffect::Alt2)
					{
						concernedNote.customSoundEffect = CustomSoundEffect::Alt2;
						edited = true;
					}
				}

				if (makeSfxAlt3)
				{
					if (concernedNote.getStepType() != HoldStepType::Hidden &&
					    concernedNote.customSoundEffect != CustomSoundEffect::Alt3)
					{
						concernedNote.customSoundEffect = CustomSoundEffect::Alt3;
						edited = true;
					}
				}

				if (makeSfxAlt4)
				{
					if (concernedNote.getStepType() != HoldStepType::Hidden &&
					    concernedNote.customSoundEffect != CustomSoundEffect::Alt4)
					{
						concernedNote.customSoundEffect = CustomSoundEffect::Alt4;
						edited = true;
					}
				}

				if (makeSfxMute)
				{
					if (concernedNote.getStepType() != HoldStepType::Hidden &&
					    concernedNote.customSoundEffect != CustomSoundEffect::Mute)
					{
						concernedNote.customSoundEffect = CustomSoundEffect::Mute;
						edited = true;
					}
				}

				// Connector SFX modifiers
				if (concernedNote.parentID != -1)
				{
					if (makeConnSfxMute)
					{
						if (concernedNote.connectorSfx != CustomSoundEffect::Mute)
						{
							concernedNote.connectorSfx = CustomSoundEffect::Mute;
							edited = true;
						}
					}
					else if (makeConnSfxAlt2)
					{
						if (concernedNote.connectorSfx != CustomSoundEffect::Alt2)
						{
							concernedNote.connectorSfx = CustomSoundEffect::Alt2;
							edited = true;
						}
					}
					else if (makeConnSfxAlt3)
					{
						if (concernedNote.connectorSfx != CustomSoundEffect::Alt3)
						{
							concernedNote.connectorSfx = CustomSoundEffect::Alt3;
							edited = true;
						}
					}
					else if (makeConnSfxAlt4)
					{
						if (concernedNote.connectorSfx != CustomSoundEffect::Alt4)
						{
							concernedNote.connectorSfx = CustomSoundEffect::Alt4;
							edited = true;
						}
					}
				}

				if (toggleConnector)
				{
					if (concernedNote.hasLine)
					{
						concernedNote.hasLine = false;
						edited = true;
					}
				}

				if (markNote)
				{
					concernedNote.marker = (concernedNote.marker % 3) + 1; // 0->1, 1->2, 2->3, 3->1
					edited = true;
				}

				if (clearNoteMarker)
				{
					if (concernedNote.marker != 0 || !concernedNote.comment.empty())
					{
						concernedNote.marker = 0;
						concernedNote.comment = "";
						edited = true;
					}
				}
			} // End of the loop over the selected notes

		}

		int hoveredSpeedChangeID = (effectiveHoveredNoteID <= -2 && effectiveHoveredNoteID > -10000) ? (-effectiveHoveredNoteID - 2) : -1;
		const auto concernedSpeedChanges = (hoveredSpeedChangeID >= 0)
			? std::initializer_list{ hoveredSpeedChangeID }
			: scoreContext.selectedSpeedChanges;

		for (int id : concernedSpeedChanges)
		{
			const auto scIt = scoreContext.score.speedChanges.find(id);
			if (scIt == scoreContext.score.speedChanges.end())
				continue;
			auto& sc = scIt->second;
			if (markNote)
			{
				sc.marker = (sc.marker % 3) + 1; // 0->1, 1->2, 2->3, 3->1
				edited = true;
			}

			if (clearNoteMarker)
			{
				if (sc.marker != 0 || !sc.comment.empty())
				{
					sc.marker = 0;
					sc.comment = "";
					edited = true;
				}
			}

			if (toggleInterpolation)
			{
				if (!sc.interpolation)
				{
					sc.interpolation = true;
					edited = true;
				}
			}

			if (toggleConnector)
			{
				if (!sc.speedAddition)
				{
					sc.speedAddition = true;
					edited = true;
				}
			}

			if (resetProps)
			{
				if (sc.interpolation || sc.speedAddition)
				{
					sc.interpolation = false;
					sc.speedAddition = false;
					edited = true;
				}
			}
		}

		int hoveredTimeSkipID = (effectiveHoveredNoteID <= -10000 && effectiveHoveredNoteID > -20000) ? (-effectiveHoveredNoteID - 10000) : -1;
		const auto concernedTimeSkips = (hoveredTimeSkipID >= 0)
			? std::initializer_list{ hoveredTimeSkipID }
			: scoreContext.selectedTimeSkips;

		for (int id : concernedTimeSkips)
		{
			const auto tsIt = scoreContext.score.timeSkips.find(id);
			if (tsIt == scoreContext.score.timeSkips.end())
				continue;
			auto& ts = tsIt->second;
			if (markNote)
			{
				ts.marker = (ts.marker % 3) + 1;
				edited = true;
			}

			if (clearNoteMarker)
			{
				if (ts.marker != 0 || !ts.comment.empty())
				{
					ts.marker = 0;
					ts.comment = "";
					edited = true;
				}
			}

			if (toggleInterpolation)
			{
				if (!ts.speedProduct)
				{
					ts.speedProduct = true;
					edited = true;
				}
			}

			if (toggleConnector)
			{
				if (!ts.late)
				{
					ts.late = true;
					edited = true;
				}
			}

			if (resetProps)
			{
				if (ts.speedProduct || ts.late)
				{
					ts.speedProduct = false;
					ts.late = false;
					edited = true;
				}
			}
		}

		int hoveredHiderID = (effectiveHoveredNoteID <= -20000) ? (-effectiveHoveredNoteID - 20000) : -1;
		const auto concernedHiders = (hoveredHiderID >= 0)
			? std::initializer_list{ hoveredHiderID }
			: scoreContext.selectedHiders;

		bool ZKeyActive = ImGui::IsKeyDown(ImGuiKey_Z);

		for (int id : concernedHiders)
		{
			const auto hIt = scoreContext.score.hiders.find(id);
			if (hIt == scoreContext.score.hiders.end())
				continue;
			auto& hider = hIt->second;

			if (markNote)
			{
				hider.marker = (hider.marker % 3) + 1;
				edited = true;
			}

			if (clearNoteMarker)
			{
				if (hider.marker != 0 || !hider.comment.empty())
				{
					hider.marker = 0;
					hider.comment = "";
					edited = true;
				}
			}

			if (toggleInterpolation)
			{
				if (!hider.interpolation)
				{
					hider.interpolation = true;
					edited = true;
				}
			}

			if (toggleConnector)
			{
				if (!hider.opacityMultiplication)
				{
					hider.opacityMultiplication = true;
					edited = true;
				}
			}

			if (resetProps)
			{
				if (hider.interpolation || hider.opacityMultiplication)
				{
					hider.interpolation = false;
					hider.opacityMultiplication = false;
					edited = true;
				}
			}
		}

		if (edited)
		{
			scoreContext.pushHistory("Update objects with the modifier keys", prev,
			                         scoreContext.score);
		}
	}

	void ScoreEditorTimeline::handleGroupSelection()
	{
	}

	void ScoreEditorTimeline::update(ScoreContext& context, EditArgs& edit)
	{
		const bool easingHeld = ImGui::IsAnyDown(config.input.speedChangeEnableEasing) || ImGui::IsKeyDown(ImGuiKey_Y);
		const bool connectorModHeld = ImGui::IsAnyDown(config.input.makeHiderConnector) || ImGui::IsKeyDown(ImGuiKey_Z);
		const bool resetHeld = ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsAnyDown(config.input.resetNoteProps);

		edit.speedChangeInterpolation = easingHeld && !resetHeld;
		edit.speedChangeSpeedProduct = edit.speedChangeInterpolation;

		edit.hiderInterpolation = easingHeld && !resetHeld;
		edit.timeSkipLate = connectorModHeld && !resetHeld;
		edit.isConnectorHider = false;

		drawnOverlapPositions.clear();
		prevSize = size;
		prevPos = position;
		dragBoxReleased = false;

		// Make space for the scrollbar and the status bar
		size = ImGui::GetContentRegionAvail() -
		       ImVec2{ ImGui::GetStyle().ScrollbarSize, UI::toolbarBtnSize.y };
		position = ImGui::GetCursorScreenPos();
		boundaries = ImRect(position, position + size);
		mouseInTimeline = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);

		laneOffset = (size.x * .5f) - (NUM_LANES * laneWidth * .5f);
		minOffset = size.y - 50;

		ImVec2 currentMousePos = ImGui::GetIO().MousePos - position;
		mouseInTimeline = mouseInTimeline &&
		                  currentMousePos.x >= 0 &&
		                  currentMousePos.x <= size.x &&
		                  currentMousePos.y >= 0 &&
		                  currentMousePos.y <= size.y;

		ImDrawList* const drawList = ImGui::GetWindowDrawList();
		drawList->PushClipRect(boundaries.Min, boundaries.Max, true);
		drawList->AddRectFilled(boundaries.Min, boundaries.Max, 0xff202020);

		if (background.isDirty())
		{
			background.resize({ size.x, size.y });
			background.process(scoreRenderer.get());
		}
		else if (prevSize.x != size.x || prevSize.y != size.y)
		{
			background.resize({ size.x, size.y });
		}

		if (config.drawBackground)
		{
			const float bgWidth = static_cast<float>(background.getWidth());
			const float bgHeight = static_cast<float>(background.getHeight());
			const ImVec2 bgPos{ position.x - (abs(bgWidth - size.x) / 2.0f),
				                position.y - (abs(bgHeight - size.y) / 2.0f) };
			drawList->AddImage((ImTextureID)background.getTextureID(), bgPos,
			                   bgPos + ImVec2{ bgWidth, bgHeight });
		}

		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left))
		{
			isHoldingNote = false;
			isMovingNote = false;
			holdingNote = 0;
		}
		else if (holdingNote > 0 &&
		         context.score.notes.find(holdingNote) == context.score.notes.end() &&
		         context.score.speedChanges.find(holdingNote) == context.score.speedChanges.end() &&
		         context.score.timeSkips.find(holdingNote) == context.score.timeSkips.end() &&
		         context.score.hiders.find(holdingNote) == context.score.hiders.end())
		{
			isHoldingNote = false;
			isMovingNote = false;
			holdingNote = 0;
		}

		// Remember whether the last mouse left click was in the timeline or not
		static bool clickedOnTimeline = false;
		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			clickedOnTimeline = mouseInTimeline;
		}

		const bool pasting = context.pasteData.pasting;
		const ImGuiIO& io = ImGui::GetIO();
		// Get mouse position relative to timeline
		mousePos = io.MousePos - position;
		mousePos.y -= offset;

		const bool isDragSelecting = (dragging || (clickedOnTimeline && ImGui::IsMouseDown(ImGuiMouseButton_Left))) && !pasting && currentMode == TimelineMode::Select;
		if ((mouseInTimeline || isHoldingNote) && !UI::isAnyPopupOpen())
		{
			if (io.KeyCtrl && !isDragSelecting)
			{
				setZoom(zoom + (io.MouseWheel * 0.1f));
			}
			else
			{
				float scrollAmount = io.MouseWheel * SCROLL_UNIT;
				offset += scrollAmount *
				          (io.KeyShift ? config.scrollSpeedShift : config.scrollSpeedNormal);
			}
		}

		if (!isHoveringNote && !isHoldingNote && !insertingHold && !pasting &&
		    currentMode == TimelineMode::Select && !UI::isAnyPopupOpen())
		{
			bool mouseInWindow = ImGui::IsWindowHovered() &&
			                    currentMousePos.x >= 0 &&
			                    currentMousePos.x <= size.x &&
			                    currentMousePos.y >= 0 &&
			                    currentMousePos.y <= size.y;

			// Clicked inside timeline window, the current mouse position is the first drag point
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && mouseInWindow)
			{
				dragStart = mousePos;
				if (!io.KeyCtrl && !io.KeyAlt &&
				    !ImGui::IsPopupOpen(IMGUI_TITLE(ICON_FA_MUSIC, "notes_timeline")))
				{
					context.selectedNotes.clear();
					context.selectedSpeedChanges.clear();
					context.selectedTimeSkips.clear();
					context.selectedHiders.clear();
				}
			}

			// Clicked and dragging inside the timeline window
			if (clickedOnTimeline && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
			    ImGui::IsMouseDragPastThreshold(0, 10.f))
			{
				dragging = true;
			}
		}

		offset = std::max(offset, minOffset);
		updateScrollingPosition();
		if (dragging && !pasting)
		{
			visualOffset = offset;
		}

		// Draw the selection rectangle after notes are rendered
		if (dragging && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !pasting)
		{
			// Calculate drag selection
			const float left = std::min(dragStart.x, mousePos.x);
			const float right = std::max(dragStart.x, mousePos.x);
			const float top = std::min(dragStart.y, mousePos.y);
			const float bottom = std::max(dragStart.y, mousePos.y);

			if (!io.KeyAlt && !io.KeyCtrl)
			{
				context.selectedNotes.clear();
				context.selectedSpeedChanges.clear();
				context.selectedTimeSkips.clear();
				context.selectedHiders.clear();
			}

			std::unordered_set<int> sublayersToDeselect;
			const float yThreshold = (notesHeight * .5f) + 2.f;
			for (const auto& [id, note] : context.score.notes)
			{
				const bool layerHidden = context.score.layers.at(note.layer_id).hidden;
				if ((layerHidden || note.layer_id != context.selectedLayer) &&
				    !context.showAllLayers)
				{
					continue;
				}
				const float x1 = laneToPosition(note.lane);
				const float x2 = laneToPosition(note.lane + note.width);
				const float y = -tickToPosition(note.tick);

				if (right > x1 && left < x2 &&
				    isWithinRange(y, top - yThreshold, bottom + yThreshold))
				{
					if (io.KeyAlt)
					{
						context.selectedNotes.erase(id);
						if (note.sublayer_id != 0) sublayersToDeselect.insert(note.sublayer_id);
					}
					else
					{
						context.selectedNotes.insert(id);
					}
				}
			}

			for (const auto& [id, sc] : context.score.speedChanges)
			{
				const float lx = laneToPosition(sc.lane);
				const float rx = laneToPosition(sc.lane + sc.width);
				const float y = -tickToPosition(sc.tick);

				if (right > lx && left < rx &&
				    (sc.layer_id == context.selectedLayer || context.showAllLayers) &&
				    isWithinRange(y, top - yThreshold, bottom + yThreshold))
				{
					if (io.KeyAlt)
					{
						context.selectedSpeedChanges.erase(id);
						if (sc.sublayer_id != 0) sublayersToDeselect.insert(sc.sublayer_id);
					}
					else
					{
						context.selectedSpeedChanges.insert(id);
					}
				}
			}

			for (const auto& [id, ts] : context.score.timeSkips)
			{
				const float lx = laneToPosition(ts.lane);
				const float rx = laneToPosition(ts.lane + ts.width);
				const float y = -tickToPosition(ts.tick);

				if (right > lx && left < rx &&
				    (ts.layer_id == context.selectedLayer || context.showAllLayers) &&
				    isWithinRange(y, top - yThreshold, bottom + yThreshold))
				{
					if (io.KeyAlt)
					{
						context.selectedTimeSkips.erase(id);
						if (ts.sublayer_id != 0) sublayersToDeselect.insert(ts.sublayer_id);
					}
					else
					{
						context.selectedTimeSkips.insert(id);
					}
				}
			}

			for (const auto& [id, h] : context.score.hiders)
			{
				const float lx = laneToPosition(h.lane);
				const float rx = laneToPosition(h.lane + h.width);
				const float y = -tickToPosition(h.tick);

				if (right > lx && left < rx &&
				    (h.layer_id == context.selectedLayer || context.showAllLayers) &&
				    isWithinRange(y, top - yThreshold, bottom + yThreshold))
				{
					if (io.KeyAlt)
					{
						context.selectedHiders.erase(id);
						if (h.sublayer_id != 0) sublayersToDeselect.insert(h.sublayer_id);
					}
					else
					{
						context.selectedHiders.insert(id);
					}
				}
			}

			if (io.KeyAlt)
			{
				for (int subId : sublayersToDeselect)
				{
					context.deselectSublayer(subId);
				}
			}

			dragging = false;
			dragBoxReleased = true;
		}


		const float x1 = getTimelineStartX();
		const float x2 = getTimelineEndX();
		const float exX1 = getTimelineStartX(context.score);
		const float exX2 = getTimelineEndX(context.score);

		// Draw the lanes
		for (int l = -2 - context.score.metadata.laneExtension;
		     l < NUM_LANES + 2 + context.score.metadata.laneExtension; ++l)
		{
			const auto x = position.x + laneToPosition(l);
			const bool isBoldLane = !(l & 1);
			const bool isMainLane = (l + 2) % 4 == 0;
			ImU32 color;
			if (l < 0 || l >= NUM_LANES)
			{
				if (std::abs(l) % 2 == 0)
				{
					color = Color::abgrToInt(std::clamp((int)(config.laneOpacity * 255), 0, 255),
					                           config.speedChangeLaneColor1.b * 255, config.speedChangeLaneColor1.g * 255,
					                           config.speedChangeLaneColor1.r * 255);
				}
				else
				{
					color = Color::abgrToInt(std::clamp((int)(config.laneOpacity * 255), 0, 255),
					                           config.speedChangeLaneColor2.b * 255, config.speedChangeLaneColor2.g * 255,
					                           config.speedChangeLaneColor2.r * 255);
				}
			}
			else
			{
				color = isMainLane
				        ? Color::abgrToInt(std::clamp((int)(config.laneOpacity * 255), 0, 255),
				                           config.mainLaneColor.b * 255, config.mainLaneColor.g * 255,
				                           config.mainLaneColor.r * 255)
				    : isBoldLane
				        ? Color::abgrToInt(std::clamp((int)(config.laneOpacity * 255), 0, 255),
				                           config.laneColor.b * 255, config.laneColor.g * 255,
				                           config.laneColor.r * 255)
				        : Color::abgrToInt(std::clamp((int)(config.laneOpacity * 255), 0, 255),
				                           config.subLaneColor.b * 255, config.subLaneColor.g * 255,
				                           config.subLaneColor.r * 255);
			}

			drawList->AddRectFilled({ x, position.y }, { x + laneWidth, position.y + size.y }, color);
		}

		// Draw the measures, the beats and the dividers
		// The measures are the thick horizontal lines on the timeline (including the beats)
		// The beats are the numbered horizontal lines on the timeline
		// The dividers are the thin horizontal lines on the timeline
		int firstTick = std::max(0, positionToTick(visualOffset - size.y));
		const int lastTick = positionToTick(visualOffset);
		int measure = accumulateMeasures(firstTick, TICKS_PER_BEAT, context.score.timeSignatures);
		firstTick = measureToTicks(measure, TICKS_PER_BEAT, context.score.timeSignatures);

		int tsIndex = findTimeSignature(measure, context.score.timeSignatures);
		int ticksPerMeasure =
		    beatsPerMeasure(context.score.timeSignatures[tsIndex]) * TICKS_PER_BEAT;
		// How many ticks in a beat; influenced by the numerator of time signatures
		int beatTicks = ticksPerMeasure / context.score.timeSignatures[tsIndex].numerator;
		// The distance in ticks between 2 dividers
		const int subdivision = (TICKS_PER_BEAT * 4) / division;

		tsIndex = findTimeSignature(measure, context.score.timeSignatures);
		ticksPerMeasure = beatsPerMeasure(context.score.timeSignatures[tsIndex]) * TICKS_PER_BEAT;

		// For the measures we're overdrawing one beat to make sure the measure string is always
		// visible
		for (auto tick = firstTick; tick < lastTick + ticksPerMeasure; tick += ticksPerMeasure)
		{
			if (context.score.timeSignatures.find(measure) != context.score.timeSignatures.end())
			{
				tsIndex = measure;
				ticksPerMeasure =
				    beatsPerMeasure(context.score.timeSignatures[tsIndex]) * TICKS_PER_BEAT;
			}

			const std::string sMeasure = std::to_string(measure);
			const float txtPos =
			    exX1 - MEASURE_WIDTH - (ImGui::CalcTextSize(sMeasure.c_str()).x * 0.5f);
			const int y = position.y - tickToPosition(tick) + visualOffset;

			drawList->AddLine(ImVec2(exX1 - MEASURE_WIDTH, y), ImVec2(exX2 + MEASURE_WIDTH, y),
			                  ImGui::ColorConvertFloat4ToU32(config.measureAndBeatColor.toImVec4()),
			                  primaryLineThickness);
			drawShadedText(drawList, ImVec2(txtPos, y), 26, measureTxtColor, sMeasure.c_str());

			++measure;
		}

		// For the dividers, snap to the sub-division before the current measure to prevent the
		// lines from jumping around
		uint8_t lineExtensionWidth{};
		int lowerBeatTick{};
		for (int tick = firstTick - (firstTick % subdivision); tick <= lastTick;
		     tick += subdivision)
		{
			const int y = position.y - tickToPosition(tick) + visualOffset;
			const int currentMeasure =
			    accumulateMeasures(tick, TICKS_PER_BEAT, context.score.timeSignatures);

			// Time signature changes on current measure
			if (context.score.timeSignatures.find(currentMeasure) !=
			        context.score.timeSignatures.end() &&
			    currentMeasure != tsIndex)
			{
				tsIndex = currentMeasure;
				ticksPerMeasure =
				    beatsPerMeasure(context.score.timeSignatures[tsIndex]) * TICKS_PER_BEAT;
				beatTicks = ticksPerMeasure / context.score.timeSignatures[tsIndex].numerator;

				// snap to sub-division again on time signature change
				tick = measureToTicks(currentMeasure, TICKS_PER_BEAT, context.score.timeSignatures);
				tick -= tick % subdivision;
			}

			// determine whether the tick is a beat relative to its measure's tick
			const int measureTicks =
			    measureToTicks(currentMeasure, TICKS_PER_BEAT, context.score.timeSignatures);

			ImU32 color;
			float thickness;
			if (!((tick - measureTicks) % beatTicks))
			{
				// Beats
				color = ImGui::ColorConvertFloat4ToU32(config.measureAndBeatColor.toImVec4());
				thickness = primaryLineThickness;
				lowerBeatTick = tick;
				lineExtensionWidth = MEASURE_WIDTH;
			}
			else if (division >= 192)
			{
				// Maximum division factor attained
				continue;
			}
			else
			{
				// Dividers: scale ruler extension width & opacity inversely by sqrt(beat fraction denominator)
				// so 1/2, 1/3, 1/4, 1/6, 1/8, 1/12, 1/16, ... of a beat are visually distinct.
				int beatOffset = ((tick - measureTicks) % beatTicks + beatTicks) % beatTicks;
				int gcdVal = (beatOffset > 0) ? std::gcd(beatOffset, beatTicks) : beatTicks;
				const float denominator = static_cast<float>(beatTicks) / static_cast<float>(std::max(1, gcdVal));
				const float invSqrt = 1.0f / std::sqrt(denominator);
				Color divColor = config.dividerColor;
				divColor.a = std::clamp(1.2f * invSqrt, 0.0f, 1.0f);
				lineExtensionWidth = static_cast<uint8_t>(std::clamp(std::lround(30.0f * invSqrt), 0L, 255L));
				color = ImGui::ColorConvertFloat4ToU32(divColor.toImVec4());
				thickness = secondaryLineThickness;
			}

			drawList->AddLine(ImVec2(exX1 - lineExtensionWidth, y),
			                  ImVec2(exX2 + lineExtensionWidth, y), color, thickness);
		} // End of the loop over the ticks

		// Draw the waveform
		if (config.drawWaveform)
		{
			drawWaveform();
		}

		// Update some useful informations
		hoverTick = snapTickFromPos(-mousePos.y);
		hoverLane = std::floor(positionToLane(mousePos.x));
		hoveredNoteID = -1;
		isHoveringNote = false;

		// Draw the cursor behind notes
		const float y = position.y - tickToPosition(context.cursorTick) + visualOffset;
		const int triPtOffset = 6;
		const int triXPos = exX1 - (triPtOffset * 2);
		drawList->AddTriangleFilled(ImVec2(triXPos, y - triPtOffset),
		                            ImVec2(triXPos, y + triPtOffset),
		                            ImVec2(triXPos + (triPtOffset * 2), y), cursorColor);
		drawList->AddLine(ImVec2(exX1, y), ImVec2(exX2, y), cursorColor,
		                  primaryLineThickness + 1.f);



		// Edit the time signature changes
		for (auto& [measure, ts] : context.score.timeSignatures)
		{
			if (timeSignatureControl(
			        context.score, ts.numerator, ts.denominator,
			        measureToTicks(ts.measure, TICKS_PER_BEAT, context.score.timeSignatures),
			        !playing))
			{
				eventEdit.editIndex = measure;
				eventEdit.editTimeSignatureNumerator = ts.numerator;
				eventEdit.editTimeSignatureDenominator = ts.denominator;
				eventEdit.editEventType = EventType::TimeSignature;
				ImGui::OpenPopup("edit_event");
			}
		}

		// Edit the BPM changes
		for (size_t index = 0; index < context.score.tempoChanges.size(); ++index)
		{
			Tempo& tempo = context.score.tempoChanges[index];
			if (bpmControl(context.score, tempo))
			{
				eventEdit.editIndex = index;
				eventEdit.editBpm = tempo.bpm;
				eventEdit.editEventType = EventType::BPM;
				ImGui::OpenPopup("edit_event");
			}
		}

		// Edit the waypoints
		for (size_t index = 0; index < context.score.waypoints.size(); ++index)
		{
			Waypoint& wp = context.score.waypoints[index];
			if (waypointControl(context.score, wp))
			{
				eventEdit.editIndex = index;
				eventEdit.editWaypointName = wp.waypoint_name;
				eventEdit.editEventType = EventType::Waypoint;
				ImGui::OpenPopup("edit_event");
			}
		}

		// Automatically open the editor for a newly created waypoint
		if (newWaypointCreated)
		{
			// The only reliable way to get the new waypoint (given that the list of waypoints is
			// sorted after each addition), is by its tick.
			const auto newWaypoint =
			    std::ranges::find(context.score.waypoints, context.cursorTick, &Waypoint::tick);
			eventEdit.editIndex = newWaypoint - context.score.waypoints.begin();
			eventEdit.editWaypointName = newWaypoint->waypoint_name;
			eventEdit.editEventType = EventType::Waypoint;
			ImGui::OpenPopup("edit_event");
			newWaypointCreated = false;
		}

		eventEditor(edit);

		// Update the song boundaries
		if (playing)
		{
			if (context.audio.isMusicInitialized() && !context.audio.isMusicAtEnd())
			{
				time = context.audio.getMusicPosition();
				if (time > 0.0f)
				{
					time += context.workingData.musicOffset / 1000.0f;
					context.cursorTick =
					    accumulateTicks(time, TICKS_PER_BEAT, context.score.tempoChanges);
				}
				else if (context.workingData.musicOffset > 0.0f)
				{
					float engineTime = context.audio.getAudioEngineAbsoluteTime();
					float elapsed = (engineTime - engineStartTime) * playbackSpeed;
					float expectedTime = playStartTime + elapsed;

					if (expectedTime < context.workingData.musicOffset / 1000.0f)
					{
						time = expectedTime;
						context.cursorTick =
						    accumulateTicks(expectedTime, TICKS_PER_BEAT, context.score.tempoChanges);
					}
				}
			}
		}

		if (context.audio.isMusicInitialized())
		{
			int startTick = accumulateTicks(context.workingData.musicOffset / 1000, TICKS_PER_BEAT,
			                                context.score.tempoChanges);
			int endTick = accumulateTicks(context.audio.getMusicEndTime(), TICKS_PER_BEAT,
			                              context.score.tempoChanges);

			float x = getTimelineEndX(context.score);
			float y1 = position.y - tickToPosition(startTick) + visualOffset;
			float y2 = position.y - tickToPosition(endTick) + visualOffset;

			drawList->AddTriangleFilled({ x, y1 }, { x + 10, y1 }, { x + 10, y1 - 10 }, 0xFFCCCCCC);
			drawList->AddTriangleFilled({ x, y2 }, { x + 10, y2 }, { x + 10, y2 + 10 }, 0xFFCCCCCC);
		}

		// This function updates isHoveringNote and the hovered note ID
		updateNotes(edit);

		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			isHoldingNote = false;
			isMovingNote = false;
			holdingNote = 0;
		}

		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			isHoldingNote = false;
			isMovingNote = false;
			holdingNote = 0;
		}

		if (isHoveringNote)
		{
			if (hoveredNoteID >= 0)
			{
				if (const auto noteIt = context.score.notes.find(hoveredNoteID);
				    noteIt != context.score.notes.end())
				{
					const auto& hoverNote = noteIt->second;
					if (hoverNote.marker > 0 && !hoverNote.comment.empty())
					{
						ImGui::SetTooltip("%s", hoverNote.comment.c_str());
					}
				}
			}
			else if (hoveredNoteID <= -2 && hoveredNoteID > -10000)
			{
				int actualSCID = -hoveredNoteID - 2;
				if (const auto scIt = context.score.speedChanges.find(actualSCID);
				    scIt != context.score.speedChanges.end())
				{
					const auto& hoverSC = scIt->second;
					if (hoverSC.marker > 0 && !hoverSC.comment.empty())
					{
						ImGui::SetTooltip("%s", hoverSC.comment.c_str());
					}
				}
			}
			else if (hoveredNoteID <= -10000 && hoveredNoteID > -20000)
			{
				int actualTSID = -hoveredNoteID - 10000;
				if (const auto tsIt = context.score.timeSkips.find(actualTSID);
				    tsIt != context.score.timeSkips.end())
				{
					const auto& hoverTS = tsIt->second;
					if (hoverTS.marker > 0 && !hoverTS.comment.empty())
					{
						ImGui::SetTooltip("%s", hoverTS.comment.c_str());
					}
				}
			}
			else if (hoveredNoteID <= -20000)
			{
				int actualHiderID = -hoveredNoteID - 20000;
				if (const auto hIt = context.score.hiders.find(actualHiderID);
				    hIt != context.score.hiders.end())
				{
					const auto& hoverH = hIt->second;
					if (hoverH.marker > 0 && !hoverH.comment.empty())
					{
						ImGui::SetTooltip("%s", hoverH.comment.c_str());
					}
				}
			}
		}

		// Delete the note under cursor or open context menu (Alt inverts default tool behavior)
		bool isAlt = ImGui::GetIO().KeyAlt;
		bool isDeleteAction = (currentMode != TimelineMode::Select) ? !isAlt : isAlt;

		if (!playing && !pasting && isHoveringNote &&
		    ImGui::IsMouseReleased(ImGuiMouseButton_Right) && isDeleteAction)
		{
			if (hoveredNoteID >= 0)
			{
				if (holdingNote == hoveredNoteID)
				{
					isHoldingNote = false;
					isMovingNote = false;
					holdingNote = 0;
				}
				context.deleteSelection({ hoveredNoteID });
			}
			else if (hoveredNoteID <= -2 && hoveredNoteID > -10000)
			{
				int actualSCID = -hoveredNoteID - 2;
				if (holdingNote == actualSCID)
				{
					isHoldingNote = false;
					isMovingNote = false;
					holdingNote = 0;
				}
				context.deleteSelection({}, { actualSCID });
			}
			else if (hoveredNoteID <= -10000 && hoveredNoteID > -20000)
			{
				int actualTSID = -hoveredNoteID - 10000;
				if (holdingNote == actualTSID)
				{
					isHoldingNote = false;
					isMovingNote = false;
					holdingNote = 0;
				}
				context.deleteSelection({}, {}, { actualTSID });
			}
			else if (hoveredNoteID <= -20000)
			{
				int actualHiderID = -hoveredNoteID - 20000;
				if (holdingNote == actualHiderID)
				{
					isHoldingNote = false;
					isMovingNote = false;
					holdingNote = 0;
				}
				context.deleteSelection({}, {}, {}, { actualHiderID });
			}
		}
		else
		{
			if (currentMode != TimelineMode::Select && isAlt && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && mouseInTimeline)
			{
				ImGui::OpenPopup(IMGUI_TITLE(ICON_FA_MUSIC, "notes_timeline"));
			}

			contextMenu();

			if (!ImGui::IsPopupOpen(IMGUI_TITLE(ICON_FA_MUSIC, "notes_timeline")))
			{
				hasRightClickedBPM = false;
			}
		}

		updateEstimateBpmDialog();

		handleGroupSelection();

		if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && mouseInTimeline && !playing && !pasting && !UI::isAnyPopupOpen())
		{
			ImGui::SetWindowFocus();
			if (isHoveringNote)
			{
				const bool ctrlDown = io.KeyCtrl;
				int sublayerID = 0;
				int noteID = -1, scID = -1, tsID = -1, hiderID = -1;

				if (hoveredNoteID >= 0)
				{
					noteID = hoveredNoteID;
					if (auto it = context.score.notes.find(noteID); it != context.score.notes.end())
						sublayerID = it->second.sublayer_id;
				}
				else if (hoveredNoteID <= -2 && hoveredNoteID > -10000)
				{
					scID = -hoveredNoteID - 2;
					if (auto it = context.score.speedChanges.find(scID); it != context.score.speedChanges.end())
						sublayerID = it->second.sublayer_id;
				}
				else if (hoveredNoteID <= -10000 && hoveredNoteID > -20000)
				{
					tsID = -hoveredNoteID - 10000;
					if (auto it = context.score.timeSkips.find(tsID); it != context.score.timeSkips.end())
						sublayerID = it->second.sublayer_id;
				}
				else if (hoveredNoteID <= -20000)
				{
					hiderID = -hoveredNoteID - 20000;
					if (auto it = context.score.hiders.find(hiderID); it != context.score.hiders.end())
						sublayerID = it->second.sublayer_id;
				}

				// If the hovered node is part of a hold and NOT in a sublayer, collect all notes in that hold
				std::vector<int> holdNoteIds;
				if (sublayerID == 0 && noteID != -1)
				{
					if (auto noteIt = context.score.notes.find(noteID); noteIt != context.score.notes.end())
					{
						const Note& n = noteIt->second;
						const int holdKey = (n.parentID != -1) ? n.parentID : n.ID;
						if (auto holdIt = context.score.holdNotes.find(holdKey); holdIt != context.score.holdNotes.end())
						{
							const HoldNote& hold = holdIt->second;
							if (context.score.notes.contains(hold.hold_start.ID))
								holdNoteIds.push_back(hold.hold_start.ID);
							for (const auto& step : hold.steps)
							{
								if (context.score.notes.contains(step.ID))
									holdNoteIds.push_back(step.ID);
							}
							if (context.score.notes.contains(hold.hold_end.ID))
								holdNoteIds.push_back(hold.hold_end.ID);
						}
					}
				}

				if (!ctrlDown)
				{
					context.selectedNotes.clear();
					context.selectedSpeedChanges.clear();
					context.selectedTimeSkips.clear();
					context.selectedHiders.clear();

					if (sublayerID != 0)
					{
						for (const auto& [id, n] : context.score.notes)
							if (n.sublayer_id == sublayerID) context.selectedNotes.insert(id);
						for (const auto& [id, sc] : context.score.speedChanges)
							if (sc.sublayer_id == sublayerID) context.selectedSpeedChanges.insert(id);
						for (const auto& [id, ts] : context.score.timeSkips)
							if (ts.sublayer_id == sublayerID) context.selectedTimeSkips.insert(id);
						for (const auto& [id, h] : context.score.hiders)
							if (h.sublayer_id == sublayerID) context.selectedHiders.insert(id);
					}
					else if (!holdNoteIds.empty())
					{
						for (int id : holdNoteIds)
							context.selectedNotes.insert(id);
					}
					else
					{
						if (noteID != -1) context.selectedNotes.insert(noteID);
						if (scID != -1) context.selectedSpeedChanges.insert(scID);
						if (tsID != -1) context.selectedTimeSkips.insert(tsID);
						if (hiderID != -1) context.selectedHiders.insert(hiderID);
					}
				}
				else
				{
					if (sublayerID != 0)
					{
						bool allSelected = true;
						for (const auto& [id, n] : context.score.notes)
							if (n.sublayer_id == sublayerID && !context.selectedNotes.contains(id)) { allSelected = false; break; }
						if (allSelected)
						{
							for (const auto& [id, sc] : context.score.speedChanges)
								if (sc.sublayer_id == sublayerID && !context.selectedSpeedChanges.contains(id)) { allSelected = false; break; }
						}
						if (allSelected)
						{
							for (const auto& [id, ts] : context.score.timeSkips)
								if (ts.sublayer_id == sublayerID && !context.selectedTimeSkips.contains(id)) { allSelected = false; break; }
						}
						if (allSelected)
						{
							for (const auto& [id, h] : context.score.hiders)
								if (h.sublayer_id == sublayerID && !context.selectedHiders.contains(id)) { allSelected = false; break; }
						}

						if (allSelected)
						{
							for (const auto& [id, n] : context.score.notes)
								if (n.sublayer_id == sublayerID) context.selectedNotes.erase(id);
							for (const auto& [id, sc] : context.score.speedChanges)
								if (sc.sublayer_id == sublayerID) context.selectedSpeedChanges.erase(id);
							for (const auto& [id, ts] : context.score.timeSkips)
								if (ts.sublayer_id == sublayerID) context.selectedTimeSkips.erase(id);
							for (const auto& [id, h] : context.score.hiders)
								if (h.sublayer_id == sublayerID) context.selectedHiders.erase(id);
						}
						else
						{
							for (const auto& [id, n] : context.score.notes)
								if (n.sublayer_id == sublayerID) context.selectedNotes.insert(id);
							for (const auto& [id, sc] : context.score.speedChanges)
								if (sc.sublayer_id == sublayerID) context.selectedSpeedChanges.insert(id);
							for (const auto& [id, ts] : context.score.timeSkips)
								if (ts.sublayer_id == sublayerID) context.selectedTimeSkips.insert(id);
							for (const auto& [id, h] : context.score.hiders)
								if (h.sublayer_id == sublayerID) context.selectedHiders.insert(id);
						}
					}
					else if (!holdNoteIds.empty())
					{
						bool allSelected = true;
						for (int id : holdNoteIds)
						{
							if (!context.selectedNotes.contains(id))
							{
								allSelected = false;
								break;
							}
						}

						if (allSelected)
						{
							for (int id : holdNoteIds)
								context.selectedNotes.erase(id);
						}
						else
						{
							for (int id : holdNoteIds)
								context.selectedNotes.insert(id);
						}
					}
					else
					{
						if (noteID != -1) { if (context.selectedNotes.contains(noteID)) context.selectedNotes.erase(noteID); else context.selectedNotes.insert(noteID); }
						if (scID != -1) { if (context.selectedSpeedChanges.contains(scID)) context.selectedSpeedChanges.erase(scID); else context.selectedSpeedChanges.insert(scID); }
						if (tsID != -1) { if (context.selectedTimeSkips.contains(tsID)) context.selectedTimeSkips.erase(tsID); else context.selectedTimeSkips.insert(tsID); }
						if (hiderID != -1) { if (context.selectedHiders.contains(hiderID)) context.selectedHiders.erase(hiderID); else context.selectedHiders.insert(hiderID); }
					}
				}
			}
			else
			{
				context.cursorTick = hoverTick;
				lastSelectedTick = context.cursorTick;
				context.scoreStats.calculateStats(context.score, context.cursorTick);
			}
		}
		else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
		         currentMode == TimelineMode::Select &&
		         !isHoveringNote && mouseInTimeline && !playing && !pasting && !UI::isAnyPopupOpen())
		{
			ImGui::SetWindowFocus();
			context.cursorTick = hoverTick;
			lastSelectedTick = context.cursorTick;
			context.scoreStats.calculateStats(context.score, context.cursorTick);
		}

		// Note selection boxes
		for (const int id : context.selectedNotes)
		{
			const Note& note = context.score.notes.at(id);

			if (!isNoteVisible(note))
			{
				continue;
			}

			if (drawHitBoxes && note.getStepType() != HoldStepType::Hidden)
			{
				continue;
			}

			const float x = position.x;
			const float y = position.y - tickToPosition(note.tick) + visualOffset;

			const ImVec2 p1{ x + laneToPosition(note.lane) - 3, y - (notesHeight * .5f) - 3 };
			const ImVec2 p2{ x + laneToPosition(note.lane + note.width) + 3,
				             y + (notesHeight * .5f) + 3 };

			drawList->AddRectFilled(p1, p2, 0x20f4f4f4, 2.f, ImDrawFlags_RoundCornersAll);
			drawList->AddRect(p1, p2, 0xcccccccc, 2.f, ImDrawFlags_RoundCornersAll, 2.f);
		}

		for (const int id : context.selectedSpeedChanges)
		{
			const SpeedChange& sc = context.score.speedChanges.at(id);

			if (!(context.showAllLayers || context.selectedLayer == sc.layer_id))
			{
				continue;
			}

			const float x = position.x;
			const float y = position.y - tickToPosition(sc.tick) + visualOffset;
			const float padding = 3.0f;

			const ImVec2 p1{ x + laneToPosition(sc.lane) - padding,
				             y - (notesHeight * .5f) - padding };
			const ImVec2 p2{ x + laneToPosition(sc.lane + sc.width) + padding,
				             y + (notesHeight * .5f) + padding };

			drawList->AddRectFilled(p1, p2, 0x20f4f4f4, 2.f, ImDrawFlags_RoundCornersAll);
			drawList->AddRect(p1, p2, 0xcccccccc, 2.f, ImDrawFlags_RoundCornersAll, 2.f);
		}

		for (const int id : context.selectedTimeSkips)
		{
			const auto tsIt = context.score.timeSkips.find(id);
			if (tsIt == context.score.timeSkips.end())
				continue;
			const TimeSkip& ts = tsIt->second;

			if (!(context.showAllLayers || context.selectedLayer == ts.layer_id))
			{
				continue;
			}

			const float x = position.x;
			const float y = position.y - tickToPosition(ts.tick) + visualOffset;
			const float padding = 3.0f;

			const ImVec2 p1{ x + laneToPosition(ts.lane) - padding,
				             y - (notesHeight * .5f) - padding };
			const ImVec2 p2{ x + laneToPosition(ts.lane + ts.width) + padding,
				             y + (notesHeight * .5f) + padding };

			drawList->AddRectFilled(p1, p2, 0x20f4f4f4, 2.f, ImDrawFlags_RoundCornersAll);
			drawList->AddRect(p1, p2, 0xcccccccc, 2.f, ImDrawFlags_RoundCornersAll, 2.f);
		}

		for (const int id : context.selectedHiders)
		{
			const auto hIt = context.score.hiders.find(id);
			if (hIt == context.score.hiders.end())
				continue;
			const Hider& h = hIt->second;

			if (!(context.showAllLayers || context.selectedLayer == h.layer_id))
			{
				continue;
			}

			const float x = position.x;
			const float y = position.y - tickToPosition(h.tick) + visualOffset;
			const float padding = 3.0f;

			const ImVec2 p1{ x + laneToPosition(h.lane) - padding,
				             y - (notesHeight * .5f) - padding };
			const ImVec2 p2{ x + laneToPosition(h.lane + h.width) + padding,
				             y + (notesHeight * .5f) + padding };

			drawList->AddRectFilled(p1, p2, 0x20f4f4f4, 2.f, ImDrawFlags_RoundCornersAll);
			drawList->AddRect(p1, p2, 0xcccccccc, 2.f, ImDrawFlags_RoundCornersAll, 2.f);
		}



		if (dragging && !pasting)
		{
			const float startX = std::min(position.x + dragStart.x, position.x + mousePos.x);
			const float endX = std::max(position.x + dragStart.x, position.x + mousePos.x);
			const float startY =
			    std::min(position.y + dragStart.y, position.y + mousePos.y) + visualOffset;
			const float endY =
			    std::max(position.y + dragStart.y, position.y + mousePos.y) + visualOffset;
			const ImVec2 start{ startX, startY };
			const ImVec2 end{ endX, endY };

			drawList->AddRectFilled(start, end, selectionColor);
			drawList->AddRect(start, end, 0xbbcccccc, 0.2f, ImDrawFlags_RoundCornersAll, 1.0f);

			ImVec2 iconPos = ImVec2(position + dragStart);
			iconPos.y += visualOffset;
			if (io.KeyCtrl)
			{
				drawList->AddText(ImGui::GetFont(), 12, iconPos, 0xdddddddd, ICON_FA_PLUS_CIRCLE);
			}
			else if (io.KeyAlt)
			{
				drawList->AddText(ImGui::GetFont(), 12, iconPos, 0xdddddddd, ICON_FA_MINUS_CIRCLE);
			}
		}

		drawList->PopClipRect();

		drawStatusbar();

		updateScrollbar();

		updateNoteSE();
		updateMetronomeSE();

		timeLastFrame = time;
		if (playing)
		{
			if (!context.audio.isMusicInitialized() || context.audio.isMusicAtEnd())
			{
				time += ImGui::GetIO().DeltaTime * playbackSpeed;
			}
			context.cursorTick = accumulateTicks(time, TICKS_PER_BEAT, context.score.tempoChanges);
			context.scoreStats.calculateStats(context.score, context.cursorTick);

			const float cursorY = tickToPosition(context.cursorTick);
			if (config.followCursorInPlayback)
			{
				const float timelineOffset = size.y * (1.0f - config.cursorPositionThreshold);
				if (cursorY >= offset - timelineOffset)
				{
					visualOffset = offset = cursorY + timelineOffset;
				}
			}
			else if (cursorY > offset)
			{
				visualOffset = offset = cursorY + size.y;
			}
		}
		else
		{
			time =
			    accumulateDuration(context.cursorTick, TICKS_PER_BEAT, context.score.tempoChanges);
		}
	}

	void ScoreEditorTimeline::updateNotes(EditArgs& edit)
	{
		// directxmath dies
		if (size.y < 10 || size.x < 10)
		{
			return;
		}

		Shader* const shader = ResourceManager::app_shaders[0];
		shader->use();
		shader->setMatrix4("projection", camera.getOffCenterOrthographicProjection(
		                                     0, size.x, position.y, position.y + size.y));

		glEnable(GL_FRAMEBUFFER_SRGB);
		framebuffer->bind();
		framebuffer->clear();
		// 1. UPDATE PASS: Update note positions, dimensions, clicks, and hovering states
		minNoteYDistance = INT_MAX;
		for (auto& [id, note] : scoreContext.score.notes)
		{
			const bool layerHidden = scoreContext.score.layers.at(note.layer_id).hidden;
			if (!isNoteVisible(note) || (layerHidden && !scoreContext.showAllLayers))
			{
				continue;
			}

			if (note.getType() == NoteType::Tap ||
			    (note.isFlick() && note.parentID == -1 &&
			     !note.isHoldStart(scoreContext.score.holdNotes)))
			{
				updateNote(note);
			}
		}

		auto isLayerHidden = [&](int layerId) -> bool {
			return (layerId >= 0 && layerId < static_cast<int>(scoreContext.score.layers.size()))
				? scoreContext.score.layers[layerId].hidden
				: false;
		};

		for (auto& [id, hold] : scoreContext.score.holdNotes)
		{
			auto startIt = scoreContext.score.notes.find(hold.hold_start.ID);
			auto endIt = scoreContext.score.notes.find(hold.hold_end.ID);
			if (startIt == scoreContext.score.notes.end() || endIt == scoreContext.score.notes.end())
			{
				continue;
			}
			Note& start = startIt->second;
			Note& end = endIt->second;

			if ((isLayerHidden(start.layer_id) || isLayerHidden(end.layer_id)) && !scoreContext.showAllLayers)
			{
				continue;
			}

			if (isNoteVisible(start))
			{
				updateNote(start);
			}

			if (isNoteVisible(end))
			{
				updateNote(end);
			}

			for (const auto& step : hold.steps)
			{
				auto midIt = scoreContext.score.notes.find(step.ID);
				if (midIt == scoreContext.score.notes.end())
				{
					continue;
				}
				Note& mid = midIt->second;

				if (isNoteVisible(mid))
				{
					updateNote(mid);
				}

				if (skipUpdateAfterSortingSteps)
				{
					break;
				}
			}
		}

		const float minModifierLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
		const float maxModifierLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

		for (auto& [id, sc] : scoreContext.score.speedChanges)
		{
			if (isLayerHidden(sc.layer_id) && !scoreContext.showAllLayers)
			{
				continue;
			}

			// We shouldn't use isNoteVisible directly, but a simple check
			float yPos = getNoteYPosFromTick(sc.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f)
				continue;

			if (sc.lane < minModifierLane || sc.lane > maxModifierLane)
				continue;

			updateSpeedChange(sc, edit);
		}

		for (auto& [id, ts] : scoreContext.score.timeSkips)
		{
			if (isLayerHidden(ts.layer_id) && !scoreContext.showAllLayers)
			{
				continue;
			}

			float yPos = getNoteYPosFromTick(ts.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f)
				continue;

			if (ts.lane < minModifierLane || ts.lane > maxModifierLane)
				continue;

			updateTimeSkip(ts, edit);
		}

		for (auto& [id, h] : scoreContext.score.hiders)
		{
			if (isLayerHidden(h.layer_id) && !scoreContext.showAllLayers)
			{
				continue;
			}

			float yPos = getNoteYPosFromTick(h.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f)
				continue;

			if (h.lane < minModifierLane || h.lane > maxModifierLane)
				continue;

			updateHider(h, edit);
		}


		// 2. RENDER PASS - Unified Batch: Hold connectors (bottom), Previews (middle), Existing notes (top)
		scoreRenderer->beginBatch();

		for (auto& [id, hold] : scoreContext.score.holdNotes)
		{
			auto startIt = scoreContext.score.notes.find(hold.hold_start.ID);
			auto endIt = scoreContext.score.notes.find(hold.hold_end.ID);
			if (startIt == scoreContext.score.notes.end() || endIt == scoreContext.score.notes.end())
			{
				continue;
			}
			Note& start = startIt->second;
			Note& end = endIt->second;

			if ((isLayerHidden(start.layer_id) || isLayerHidden(end.layer_id)) && !scoreContext.showAllLayers)
			{
				continue;
			}

			drawHoldNote(scoreContext.score.notes, hold, currentLayerTint,
			             scoreContext.showAllLayers ? -1 : scoreContext.selectedLayer,
			             0, 0, false, true, false); // drawNotes = false, drawConnectors = true, isPreview = false
		}

		const auto pasting = scoreContext.pasteData.pasting;
		if (pasting && !playing)
		{
			if (mouseInTimeline)
			{
				scoreContext.pasteData.offsetTicks = hoverTick;
				hoverLane = std::floor(positionToLane(mousePos.x));
			}

			previewPaste();

			if (mouseInTimeline)
			{
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				{
					scoreContext.confirmPaste();
				}
				else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
				{
					scoreContext.cancelPaste();
				}
			}
			else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
			{
				scoreContext.cancelPaste();
			}
		}

		if (mouseInTimeline && !isHoldingNote && currentMode != TimelineMode::Select && !pasting &&
		    !playing && !UI::isAnyPopupOpen())
		{
			previewInput(edit);
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hoverTick >= 0 && !isHoveringNote)
			{
				executeInput(edit);
			}

			if (insertingHold && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				insertHold(edit);
				insertingHold = false;
			}
		}
		else
		{
			insertingHold = false;
		}

		for (auto& [id, note] : scoreContext.score.notes)
		{
			if (!isNoteVisible(note) || (isLayerHidden(note.layer_id) && !scoreContext.showAllLayers))
			{
				continue;
			}

			if (note.getType() == NoteType::Tap ||
			    (note.isFlick() && note.parentID == -1 &&
			     !note.isHoldStart(scoreContext.score.holdNotes)))
			{
				drawNote(note,
				         (scoreContext.showAllLayers || note.layer_id == scoreContext.selectedLayer)
				             ? currentLayerTint
				             : otherLayerTint,
				         0, 0,
				         note.layer_id == scoreContext.selectedLayer,
				         false); // isPreview = false
			}
		}

		for (auto& [id, hold] : scoreContext.score.holdNotes)
		{
			auto startIt = scoreContext.score.notes.find(hold.hold_start.ID);
			auto endIt = scoreContext.score.notes.find(hold.hold_end.ID);
			if (startIt == scoreContext.score.notes.end() || endIt == scoreContext.score.notes.end())
			{
				continue;
			}
			Note& start = startIt->second;
			Note& end = endIt->second;

			if ((isLayerHidden(start.layer_id) || isLayerHidden(end.layer_id)) && !scoreContext.showAllLayers)
			{
				continue;
			}

			drawHoldNote(scoreContext.score.notes, hold, currentLayerTint,
			             scoreContext.showAllLayers ? -1 : scoreContext.selectedLayer,
			             0, 0, true, false, false); // drawNotes = true, drawConnectors = false, isPreview = false
		}

		for (auto& [id, sc] : scoreContext.score.speedChanges)
		{
			if (isLayerHidden(sc.layer_id) && !scoreContext.showAllLayers)
			{
				continue;
			}

			// We shouldn't use isNoteVisible directly, but a simple check
			float yPos = getNoteYPosFromTick(sc.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f)
				continue;

			const float minModifierLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
			const float maxModifierLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

			if (sc.lane < minModifierLane || sc.lane > maxModifierLane)
				continue;

			drawSpeedChangeNote(
			    sc,
			    (scoreContext.showAllLayers || sc.layer_id == scoreContext.selectedLayer)
			        ? currentLayerTint
			        : otherLayerTint,
			    0, 0, sc.layer_id == scoreContext.selectedLayer,
			    false); // isPreview = false
		}

		for (auto& [id, ts] : scoreContext.score.timeSkips)
		{
			if (isLayerHidden(ts.layer_id) && !scoreContext.showAllLayers)
			{
				continue;
			}

			float yPos = getNoteYPosFromTick(ts.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f)
				continue;

			if (ts.lane < minModifierLane || ts.lane > maxModifierLane)
				continue;

			drawTimeSkipNote(
			    ts,
			    (scoreContext.showAllLayers || ts.layer_id == scoreContext.selectedLayer)
			        ? currentLayerTint
			        : otherLayerTint,
			    0, 0, ts.layer_id == scoreContext.selectedLayer,
			    false); // isPreview = false
		}

		for (auto& [id, h] : scoreContext.score.hiders)
		{
			if (isLayerHidden(h.layer_id) && !scoreContext.showAllLayers)
			{
				continue;
			}

			float yPos = getNoteYPosFromTick(h.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f)
				continue;

			if (h.lane < minModifierLane || h.lane > maxModifierLane)
				continue;

			drawHiderNote(
			    h,
			    (scoreContext.showAllLayers || h.layer_id == scoreContext.selectedLayer)
			        ? currentLayerTint
			        : otherLayerTint,
			    0, 0, h.layer_id == scoreContext.selectedLayer,
			    false); // isPreview = false
		}
		drawDragBoundIndicators();
		skipUpdateAfterSortingSteps = false;

		scoreRenderer->endBatch();

		glDisable(GL_FRAMEBUFFER_SRGB);
		glDisable(GL_DEPTH_TEST);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);

		ImDrawList* const drawList = ImGui::GetWindowDrawList();
		drawList->AddImage((ImTextureID)framebuffer->getTexture(), position, position + size);

		// Draw speed change texts on top of the OpenGL timeline image
		for (const auto& [_, speedChange] : scoreContext.score.speedChanges)
		{
			if (isLayerHidden(speedChange.layer_id) && !scoreContext.showAllLayers) continue;

			// Check if visible
			float yPos = getNoteYPosFromTick(speedChange.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f) continue;

			drawSpeedChangeText(speedChange);
		}

		// Draw time skip texts on top of the OpenGL timeline image
		for (const auto& [_, ts] : scoreContext.score.timeSkips)
		{
			if (isLayerHidden(ts.layer_id) && !scoreContext.showAllLayers) continue;

			float yPos = getNoteYPosFromTick(ts.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f) continue;

			bool isOnSelectedLayer = (ts.layer_id == scoreContext.selectedLayer);
			Color tint = isOnSelectedLayer ? Color(1.0f, 1.0f, 1.0f, 1.0f) : Color(0.6f, 0.6f, 0.6f, 0.6f);
			drawTimeSkipText(ts, tint);
		}

		// Draw hider texts on top of the OpenGL timeline image
		for (const auto& [_, h] : scoreContext.score.hiders)
		{
			if (isLayerHidden(h.layer_id) && !scoreContext.showAllLayers) continue;

			float yPos = getNoteYPosFromTick(h.tick);
			if (yPos < 0.f || yPos > size.y + position.y + 100.f) continue;

			bool isOnSelectedLayer = (h.layer_id == scoreContext.selectedLayer);
			Color tint = isOnSelectedLayer ? Color(1.0f, 1.0f, 1.0f, 1.0f) : Color(0.6f, 0.6f, 0.6f, 0.6f);
			drawHiderText(h, tint);
		}


		if (pasting)
		{
			for (const auto& [_, sc] : scoreContext.pasteData.speedChanges)
			{
				float yPos = getNoteYPosFromTick(sc.tick + hoverTick);
				if (yPos < position.y || yPos > position.y + size.y) continue;

				drawSpeedChangeText(sc, hoverTick, scoreContext.pasteData.offsetLane);
			}

			for (const auto& [_, ts] : scoreContext.pasteData.timeSkips)
			{
				float yPos = getNoteYPosFromTick(ts.tick + hoverTick);
				if (yPos < position.y || yPos > position.y + size.y) continue;

				drawTimeSkipText(ts, hoverTint, hoverTick, scoreContext.pasteData.offsetLane, true, true);
			}

			for (const auto& [_, h] : scoreContext.pasteData.hiders)
			{
				float yPos = getNoteYPosFromTick(h.tick + hoverTick);
				if (yPos < position.y || yPos > position.y + size.y) continue;

				drawHiderText(h, hoverTint, hoverTick, scoreContext.pasteData.offsetLane, true, true);
			}
		}

		if (currentMode == TimelineMode::InsertSpeedChange && mouseInTimeline && !playing && !pasting && !isHoldingNote && !UI::isAnyPopupOpen())
		{
			int snappedHoverLane = std::floor(positionToLane(mousePos.x));
			float previewLane = (float)speedChangeLaneFromCenterPosition(scoreContext.score, snappedHoverLane, edit.noteWidth);
			bool exists = false;
			for (const auto& [_, sc] : scoreContext.score.speedChanges)
			{
				if (sc.tick == hoverTick && sc.lane == previewLane && sc.layer_id == scoreContext.selectedLayer)
				{
					exists = true;
					break;
				}
			}

			if (!exists)
			{
				SpeedChange scPreview{};
				scPreview.ID = -1;
				scPreview.tick = hoverTick;
				scPreview.lane = previewLane;
				scPreview.width = edit.noteWidth;
				scPreview.speed = 1.0f;
				scPreview.layer_id = scoreContext.selectedLayer;
				scPreview.interpolation = edit.speedChangeInterpolation;
				scPreview.speedAddition = edit.timeSkipLate;

				drawSpeedChangeText(scPreview);
			}
		}

		if (currentMode == TimelineMode::InsertTimeSkip && mouseInTimeline && !playing && !pasting && !isHoldingNote && !UI::isAnyPopupOpen())
		{
			int snappedHoverLane = std::floor(positionToLane(mousePos.x));
			float previewLane = (float)speedChangeLaneFromCenterPosition(scoreContext.score, snappedHoverLane, edit.noteWidth);
			bool exists = false;
			for (const auto& [_, ts] : scoreContext.score.timeSkips)
			{
				if (ts.tick == hoverTick && ts.lane == previewLane && ts.layer_id == scoreContext.selectedLayer)
				{
					exists = true;
					break;
				}
			}

			if (!exists)
			{
				TimeSkip tsPreview{};
				tsPreview.ID = -1;
				tsPreview.tick = hoverTick;
				tsPreview.lane = previewLane;
				tsPreview.width = edit.noteWidth;
				tsPreview.skip = edit.timeSkipValue;
				tsPreview.layer_id = scoreContext.selectedLayer;
				tsPreview.speedProduct = edit.speedChangeInterpolation || edit.speedChangeSpeedProduct;
				tsPreview.late = edit.timeSkipLate;

				drawTimeSkipText(tsPreview, hoverTint, 0, 0, true, true);
			}
		}

		if ((currentMode == TimelineMode::InsertHider || currentMode == TimelineMode::InsertConnectorHider) && mouseInTimeline && !playing && !pasting && !isHoldingNote && !UI::isAnyPopupOpen())
		{
			bool isConnector = (currentMode == TimelineMode::InsertConnectorHider);
			int snappedHoverLane = std::floor(positionToLane(mousePos.x));
			float previewLane = (float)speedChangeLaneFromCenterPosition(scoreContext.score, snappedHoverLane, edit.noteWidth);
			bool exists = false;
			for (const auto& [_, h] : scoreContext.score.hiders)
			{
				if (h.tick == hoverTick && h.lane == previewLane && h.layer_id == scoreContext.selectedLayer && h.isConnector == isConnector)
				{
					exists = true;
					break;
				}
			}

			if (!exists)
			{
				Hider hPreview{};
				hPreview.ID = -1;
				hPreview.tick = hoverTick;
				hPreview.lane = previewLane;
				hPreview.width = edit.noteWidth;
				hPreview.opacity = edit.hiderOpacity;
				hPreview.layer_id = scoreContext.selectedLayer;
				hPreview.isConnector = isConnector;
				hPreview.interpolation = edit.speedChangeInterpolation || edit.hiderInterpolation;
				hPreview.opacityMultiplication = edit.timeSkipLate;

				drawHiderText(hPreview, hoverTint, 0, 0, true, true);
			}
		}

		handleKeyboardShortcuts();
	}

	void ScoreEditorTimeline::previewPaste()
	{
		scoreContext.pasteData.offsetLane =
		    std::clamp(hoverLane - scoreContext.pasteData.midLane,
		               scoreContext.pasteData.minLaneOffset, scoreContext.pasteData.maxLaneOffset);

		for (auto& [_, note] : scoreContext.pasteData.notes)
		{
			if (isNoteVisible(note, hoverTick) && !note.isHold(scoreContext.pasteData.holds))
			{
				drawNote(note, hoverTint, hoverTick, scoreContext.pasteData.offsetLane,
				         scoreContext.showAllLayers || note.layer_id == scoreContext.selectedLayer, true);
			}
		}

		for (const auto& [_, hold] : scoreContext.pasteData.holds)
		{
			drawHoldNote(scoreContext.pasteData.notes, hold, hoverTint, -1, hoverTick,
			             scoreContext.pasteData.offsetLane, true, true, true);
		}

		for (const auto& [_, sc] : scoreContext.pasteData.speedChanges)
		{
			drawSpeedChangeNote(sc, hoverTint, hoverTick, scoreContext.pasteData.offsetLane, true, true);
		}

		for (const auto& [_, ts] : scoreContext.pasteData.timeSkips)
		{
			drawTimeSkipNote(ts, hoverTint, hoverTick, scoreContext.pasteData.offsetLane, true, true);
		}

		for (const auto& [_, h] : scoreContext.pasteData.hiders)
		{
			drawHiderNote(h, hoverTint, hoverTick, scoreContext.pasteData.offsetLane, true, true);
		}
	}

	void ScoreEditorTimeline::updateInputNotes(const Score& score, const EditArgs& edit)
	{
		int snappedHoverLane = std::floor(positionToLane(mousePos.x));
		int lane = laneFromCenterPosition(score, snappedHoverLane, edit.noteWidth);
		int width = edit.noteWidth;
		int tick = hoverTick;

		inputNotes.tap.lane = lane;
		inputNotes.tap.width = width;
		inputNotes.tap.tick = tick;

		NoteType flickType = NoteType::Tap;
		if (ImGui::IsAnyDown(config.input.makeFlickLeft))
			flickType = NoteType::FlickLeft;
		else if (ImGui::IsAnyDown(config.input.makeFlickRight))
			flickType = NoteType::FlickRight;
		else if (ImGui::IsAnyDown(config.input.makeFlickUp))
			flickType = NoteType::FlickUp;
		else if (ImGui::IsAnyDown(config.input.makeFlickDown))
			flickType = NoteType::FlickDown;

		inputNotes.tap.setType(flickType);

		inputNotes.holdStep.lane = lane;
		inputNotes.holdStep.width = width;
		inputNotes.holdStep.tick = tick;
		HoldStepType holdStepType = HoldStepType::Normal;
		if (ImGui::IsAnyDown(config.input.makeMidSkipped))
			holdStepType = HoldStepType::Skip;
		else if (ImGui::IsAnyDown(config.input.makeHoldNoteHidden))
			holdStepType = HoldStepType::Hidden;
		inputNotes.holdStep.setStepType(holdStepType);
		inputNotes.holdStep.setType(
		    (flickType == NoteType::Tap || holdStepType == HoldStepType::Hidden)
		        ? NoteType::HoldMid
		        : flickType);

		HoldStepType holdStartEndType = HoldStepType::Normal;
		if (ImGui::IsAnyDown(config.input.makeHoldNoteHidden))
			holdStartEndType = HoldStepType::Hidden;

		if (insertingHold)
		{
			inputNotes.holdEnd.lane = lane;
			inputNotes.holdEnd.width = width;
			inputNotes.holdEnd.tick = tick;
			inputNotes.holdEnd.setStepType(holdStartEndType);
			inputNotes.holdEnd.setType(
			    (flickType == NoteType::Tap || holdStartEndType == HoldStepType::Hidden)
			        ? NoteType::HoldEnd
			        : flickType);
		}
		else
		{
			inputNotes.holdStart.lane = lane;
			inputNotes.holdStart.width = width;
			inputNotes.holdStart.tick = tick;
			inputNotes.holdStart.setStepType(holdStartEndType);
			inputNotes.holdStart.setType(
			    (flickType == NoteType::Tap || holdStartEndType == HoldStepType::Hidden)
			        ? NoteType::HoldStart
			        : flickType);
		}

		inputNotes.flickLeft.lane = lane;
		inputNotes.flickLeft.width = width;
		inputNotes.flickLeft.tick = tick;

		inputNotes.flickRight.lane = lane;
		inputNotes.flickRight.width = width;
		inputNotes.flickRight.tick = tick;

		inputNotes.flickUp.lane = lane;
		inputNotes.flickUp.width = width;
		inputNotes.flickUp.tick = tick;

		inputNotes.flickDown.lane = lane;
		inputNotes.flickDown.width = width;
		inputNotes.flickDown.tick = tick;

		CustomSoundEffect sfx = CustomSoundEffect::Default;
		bool sfxModifierHeld = false;
		if (ImGui::IsAnyDown(config.input.makeSfxAlt2)) { sfx = CustomSoundEffect::Alt2; sfxModifierHeld = true; }
		else if (ImGui::IsAnyDown(config.input.makeSfxAlt3)) { sfx = CustomSoundEffect::Alt3; sfxModifierHeld = true; }
		else if (ImGui::IsAnyDown(config.input.makeSfxAlt4)) { sfx = CustomSoundEffect::Alt4; sfxModifierHeld = true; }
		else if (ImGui::IsAnyDown(config.input.makeSfxMute)) { sfx = CustomSoundEffect::Mute; sfxModifierHeld = true; }

		CustomSoundEffect connSfx = CustomSoundEffect::Default;
		bool connSfxModifierHeld = false;
		if (ImGui::IsAnyDown(config.input.makeConnSfxAlt2)) { connSfx = CustomSoundEffect::Alt2; connSfxModifierHeld = true; }
		else if (ImGui::IsAnyDown(config.input.makeConnSfxAlt3)) { connSfx = CustomSoundEffect::Alt3; connSfxModifierHeld = true; }
		else if (ImGui::IsAnyDown(config.input.makeConnSfxAlt4)) { connSfx = CustomSoundEffect::Alt4; connSfxModifierHeld = true; }
		else if (ImGui::IsAnyDown(config.input.makeConnSfxMute)) { connSfx = CustomSoundEffect::Mute; connSfxModifierHeld = true; }

		// Helper to resolve note SFX based on note type and defaults
		auto getNoteSfx = [sfxModifierHeld, sfx](bool isFlick, int defaultSfx)
		{
			return sfxModifierHeld ? sfx : (CustomSoundEffect)defaultSfx;
		};

		inputNotes.tap.customSoundEffect = getNoteSfx(inputNotes.tap.isFlick(), inputNotes.tap.isFlick() ? config.defaultFlickSfx : config.defaultTapSfx);
		inputNotes.holdStart.customSoundEffect =
		    inputNotes.holdStart.getStepType() == HoldStepType::Hidden
		        ? CustomSoundEffect::Default
		        : (sfxModifierHeld ? sfx : (CustomSoundEffect)config.defaultHoldStartSfx);
		inputNotes.holdEnd.customSoundEffect =
		    inputNotes.holdEnd.getStepType() == HoldStepType::Hidden
		        ? CustomSoundEffect::Default
		        : getNoteSfx(inputNotes.holdEnd.isFlick(), inputNotes.holdEnd.isFlick() ? config.defaultFlickSfx : config.defaultTickSfx);
		inputNotes.holdStep.customSoundEffect =
		    inputNotes.holdStep.getStepType() == HoldStepType::Hidden
		        ? CustomSoundEffect::Default
		        : getNoteSfx(inputNotes.holdStep.isFlick(), inputNotes.holdStep.isFlick() ? config.defaultFlickSfx : config.defaultTickSfx);

		inputNotes.flickLeft.customSoundEffect = sfxModifierHeld ? sfx : (CustomSoundEffect)config.defaultFlickSfx;
		inputNotes.flickRight.customSoundEffect = sfxModifierHeld ? sfx : (CustomSoundEffect)config.defaultFlickSfx;
		inputNotes.flickUp.customSoundEffect = sfxModifierHeld ? sfx : (CustomSoundEffect)config.defaultFlickSfx;
		inputNotes.flickDown.customSoundEffect = sfxModifierHeld ? sfx : (CustomSoundEffect)config.defaultFlickSfx;

		inputNotes.holdStart.connectorSfx = connSfxModifierHeld ? connSfx : (CustomSoundEffect)config.defaultConnectorSfx;
		inputNotes.holdEnd.connectorSfx = connSfxModifierHeld ? connSfx : (CustomSoundEffect)config.defaultConnectorSfx;
		inputNotes.holdStep.connectorSfx = connSfxModifierHeld ? connSfx : (CustomSoundEffect)config.defaultConnectorSfx;

		ShortenToWindowType shortenType = ShortenToWindowType::None;
		if (ImGui::IsAnyDown(config.input.shortenToPerfectWindow))
			shortenType = ShortenToWindowType::Perfect;
		if (ImGui::IsAnyDown(config.input.shortenToGreatWindow))
			shortenType = ShortenToWindowType::Great;
		if (ImGui::IsAnyDown(config.input.shortenToGoodWindow))
			shortenType = ShortenToWindowType::Good;
		if (ImGui::IsAnyDown(config.input.resetNoteProps))
			shortenType = ShortenToWindowType::None;

		inputNotes.tap.earlyWindowShortenType = shortenType;
		inputNotes.flickLeft.earlyWindowShortenType = shortenType;
		inputNotes.flickRight.earlyWindowShortenType = shortenType;
		inputNotes.flickUp.earlyWindowShortenType = shortenType;
		inputNotes.flickDown.earlyWindowShortenType = shortenType;

		if (inputNotes.holdStep.getStepType() == HoldStepType::Hidden)
		{
			inputNotes.holdStep.earlyWindowShortenType = ShortenToWindowType::None;
		}
		else if (!inputNotes.holdStep.isFlick() && shortenType == ShortenToWindowType::Good)
		{
			if (ImGui::IsAnyDown(config.input.shortenToGreatWindow))
				inputNotes.holdStep.earlyWindowShortenType = ShortenToWindowType::Great;
			else if (ImGui::IsAnyDown(config.input.shortenToPerfectWindow))
				inputNotes.holdStep.earlyWindowShortenType = ShortenToWindowType::Perfect;
			else
				inputNotes.holdStep.earlyWindowShortenType = ShortenToWindowType::None;
		}
		else
		{
			inputNotes.holdStep.earlyWindowShortenType = shortenType;
		}

		if (insertingHold)
		{
			if (inputNotes.holdEnd.getStepType() == HoldStepType::Hidden)
			{
				inputNotes.holdEnd.earlyWindowShortenType = ShortenToWindowType::None;
			}
			else if (!inputNotes.holdEnd.isFlick() && shortenType == ShortenToWindowType::Good)
			{
				if (ImGui::IsAnyDown(config.input.shortenToGreatWindow))
					inputNotes.holdEnd.earlyWindowShortenType = ShortenToWindowType::Great;
				else if (ImGui::IsAnyDown(config.input.shortenToPerfectWindow))
					inputNotes.holdEnd.earlyWindowShortenType = ShortenToWindowType::Perfect;
				else
					inputNotes.holdEnd.earlyWindowShortenType = ShortenToWindowType::None;
			}
			else
			{
				inputNotes.holdEnd.earlyWindowShortenType = shortenType;
			}
		}
		else
		{
			inputNotes.holdStart.earlyWindowShortenType =
			    inputNotes.holdStart.getStepType() == HoldStepType::Hidden
			        ? ShortenToWindowType::None
			        : shortenType;
		}

		bool simlineInvertedHeld = ImGui::IsAnyDown(config.input.makeHiderConnector);
		inputNotes.tap.hasLine = !simlineInvertedHeld;
		if (insertingHold)
		{
			inputNotes.holdEnd.hasLine = !simlineInvertedHeld;
		}
		else
		{
			inputNotes.holdStart.hasLine = !simlineInvertedHeld;
		}
		inputNotes.holdStep.hasLine = !simlineInvertedHeld;
		inputNotes.flickLeft.hasLine = !simlineInvertedHeld;
		inputNotes.flickRight.hasLine = !simlineInvertedHeld;
		inputNotes.flickUp.hasLine = !simlineInvertedHeld;
		inputNotes.flickDown.hasLine = !simlineInvertedHeld;
	}

	void ScoreEditorTimeline::insertEvent(const EditArgs& edit)
	{
		if (currentMode == TimelineMode::InsertBPM)
		{
			for (const auto& tempo : scoreContext.score.tempoChanges)
			{
				if (tempo.tick == hoverTick)
				{
					return;
				}
			}

			Score prev = scoreContext.score;
			scoreContext.score.tempoChanges.push_back({ hoverTick, edit.bpm });
			std::sort(scoreContext.score.tempoChanges.begin(),
			          scoreContext.score.tempoChanges.end(),
			          [](const auto& a, const auto& b) { return a.tick < b.tick; });
			scoreContext.pushHistory("Insert BPM change", prev, scoreContext.score);
		}
		else if (currentMode == TimelineMode::InsertTimeSign)
		{
			const auto measure =
			    accumulateMeasures(hoverTick, TICKS_PER_BEAT, scoreContext.score.timeSignatures);
			if (scoreContext.score.timeSignatures.find(measure) !=
			    scoreContext.score.timeSignatures.end())
			{
				return;
			}

			Score prev = scoreContext.score;
			scoreContext.score.timeSignatures[measure] = { measure, edit.timeSignatureNumerator,
				                                           edit.timeSignatureDenominator };
			scoreContext.pushHistory("Insert time signature", prev, scoreContext.score);
		}
		else if (currentMode == TimelineMode::InsertSpeedChange)
		{
			const float insertLane =
			    (float)speedChangeLaneFromCenterPosition(scoreContext.score, hoverLane, edit.noteWidth);
			for (const auto& [_, sc] : scoreContext.score.speedChanges)
			{
				if (sc.tick == hoverTick && sc.lane == insertLane &&
				    sc.layer_id == scoreContext.selectedLayer)
				{
					return;
				}
			}

			Score prev = scoreContext.score;

			const auto id = nextSpeedChangeID++;
			bool interpolation = edit.speedChangeInterpolation;

			scoreContext.score.speedChanges[id] = {
				id,
				hoverTick,
				1.0f,
				scoreContext.selectedLayer,
				0,
				(float)speedChangeLaneFromCenterPosition(scoreContext.score, hoverLane, edit.noteWidth),
				(float)edit.noteWidth,
				interpolation,
				false,
				edit.timeSkipLate
			};

			scoreContext.clearSelection();
			scoreContext.selectedSpeedChanges.insert(id);

			scoreContext.pushHistory("Insert speed (timescale) change", prev, scoreContext.score);
		}
		else if (currentMode == TimelineMode::InsertTimeSkip)
		{
			const float insertLane =
			    (float)speedChangeLaneFromCenterPosition(scoreContext.score, hoverLane, edit.noteWidth);

			for (const auto& [_, ts] : scoreContext.score.timeSkips)
			{
				if (ts.tick == hoverTick && ts.lane == insertLane &&
				    ts.layer_id == scoreContext.selectedLayer)
				{
					return;
				}
			}

			Score prev = scoreContext.score;

			const auto id = nextTimeSkipID++;
			scoreContext.score.timeSkips[id] = TimeSkip{
				id,
				hoverTick,
				edit.timeSkipValue,
				scoreContext.selectedLayer,
				0,
				insertLane,
				(float)edit.noteWidth,
				edit.speedChangeInterpolation || edit.speedChangeSpeedProduct,
				0,
				"",
				edit.timeSkipLate
			};

			scoreContext.clearSelection();
			scoreContext.selectedTimeSkips.insert(id);

			scoreContext.pushHistory("Insert time skip", prev, scoreContext.score);
		}
		else if (currentMode == TimelineMode::InsertHider || currentMode == TimelineMode::InsertConnectorHider)
		{
			bool isConnector = (currentMode == TimelineMode::InsertConnectorHider);
			const float insertLane =
			    (float)speedChangeLaneFromCenterPosition(scoreContext.score, hoverLane, edit.noteWidth);

			for (const auto& [_, hider] : scoreContext.score.hiders)
			{
				if (hider.tick == hoverTick && hider.lane == insertLane &&
				    hider.layer_id == scoreContext.selectedLayer && hider.isConnector == isConnector)
				{
					return;
				}
			}

			Score prev = scoreContext.score;

			const auto id = nextHiderID++;
			scoreContext.score.hiders[id] = Hider{
				id,
				hoverTick,
				edit.hiderOpacity,
				scoreContext.selectedLayer,
				0,
				insertLane,
				(float)edit.noteWidth,
				edit.speedChangeInterpolation || edit.hiderInterpolation,
				isConnector,
				edit.timeSkipLate,
				0,
				""
			};

			scoreContext.clearSelection();
			scoreContext.selectedHiders.insert(id);

			scoreContext.pushHistory("Insert hider", prev, scoreContext.score);
		}
	}

	void ScoreEditorTimeline::previewInput(const EditArgs& edit)
	{
		updateInputNotes(scoreContext.score, edit);
		switch (currentMode)
		{
		case TimelineMode::InsertHoldStart:
			if (insertingHold)
			{
				Color connTint = hoverTint;
				if (inputNotes.holdStart.connectorSfx == CustomSoundEffect::Alt2)
					connTint = Color(1.0f, 0.5f, 0.0f, hoverTint.a);
				else if (inputNotes.holdStart.connectorSfx == CustomSoundEffect::Alt3)
					connTint = Color(0.0f, 0.75f, 0.75f, hoverTint.a);
				else if (inputNotes.holdStart.connectorSfx == CustomSoundEffect::Alt4)
					connTint = Color(0.5f, 0.0f, 0.5f, hoverTint.a);
				else if (inputNotes.holdStart.connectorSfx == CustomSoundEffect::Mute)
					connTint = Color(1.0f, 0.0f, 0.0f, hoverTint.a);

				drawHoldCurve(inputNotes.holdStart, inputNotes.holdEnd, connTint, 0, 0, 1.f, 1.f,
				              -1, inputNotes.holdStart.connectorSfx, true);
				drawNote(inputNotes.holdStart, hoverTint, 0, 0, true, true);
				drawNote(inputNotes.holdEnd, hoverTint, 0, 0, true, true);
			}
			else
			{
				drawNote(inputNotes.holdStart, hoverTint, 0, 0, true, true);
			}
			break;

		case TimelineMode::InsertHoldMid:
			drawNote(inputNotes.holdStep, hoverTint, 0, 0, true, true);
			break;

		case TimelineMode::InsertBPM:
			bpmControl(scoreContext.score, edit.bpm, hoverTick, false);
			break;

		case TimelineMode::InsertTimeSign:
			timeSignatureControl(scoreContext.score, edit.timeSignatureNumerator,
			                     edit.timeSignatureDenominator, hoverTick, false);
			break;

		case TimelineMode::InsertTimeSkip:
		{
			float previewLane = (float)speedChangeLaneFromCenterPosition(scoreContext.score, hoverLane, edit.noteWidth);

			bool exists = false;
			for (const auto& [_, ts] : scoreContext.score.timeSkips)
			{
				if (ts.tick == hoverTick && ts.lane == previewLane && ts.layer_id == scoreContext.selectedLayer)
				{
					exists = true;
					break;
				}
			}

			if (!exists)
			{
				TimeSkip tsPreview{};
				tsPreview.ID = -1;
				tsPreview.tick = hoverTick;
				tsPreview.lane = previewLane;
				tsPreview.width = edit.noteWidth;
				tsPreview.skip = edit.timeSkipValue;
				tsPreview.layer_id = scoreContext.selectedLayer;
				tsPreview.speedProduct = edit.speedChangeInterpolation || edit.speedChangeSpeedProduct;
				tsPreview.late = edit.timeSkipLate;
				drawTimeSkipNote(tsPreview, hoverTint, 0, 0, true, true);
			}
			break;
		}

		case TimelineMode::InsertHider:
		case TimelineMode::InsertConnectorHider:
		{
			bool isConnector = (currentMode == TimelineMode::InsertConnectorHider);
			float previewLane = (float)speedChangeLaneFromCenterPosition(scoreContext.score, hoverLane, edit.noteWidth);

			bool exists = false;
			for (const auto& [_, h] : scoreContext.score.hiders)
			{
				if (h.tick == hoverTick && h.lane == previewLane && h.layer_id == scoreContext.selectedLayer && h.isConnector == isConnector)
				{
					exists = true;
					break;
				}
			}

			if (!exists)
			{
				Hider hPreview{};
				hPreview.ID = -1;
				hPreview.tick = hoverTick;
				hPreview.lane = previewLane;
				hPreview.width = edit.noteWidth;
				hPreview.opacity = edit.hiderOpacity;
				hPreview.layer_id = scoreContext.selectedLayer;
				hPreview.isConnector = isConnector;
				hPreview.interpolation = edit.speedChangeInterpolation || edit.hiderInterpolation;
				hPreview.opacityMultiplication = edit.timeSkipLate;
				drawHiderNote(hPreview, hoverTint, 0, 0, true, true);
			}
			break;
		}

		case TimelineMode::InsertSpeedChange:
		{
			float previewLane = (float)speedChangeLaneFromCenterPosition(scoreContext.score, hoverLane, edit.noteWidth);
			bool exists = false;
			for (const auto& [_, sc] : scoreContext.score.speedChanges)
			{
				if (sc.tick == hoverTick && sc.lane == previewLane && sc.layer_id == scoreContext.selectedLayer)
				{
					exists = true;
					break;
				}
			}

			if (!exists)
			{
				SpeedChange scPreview{};
				scPreview.ID = -1;
				scPreview.tick = hoverTick;
				scPreview.lane = previewLane;
				scPreview.width = edit.noteWidth;
				scPreview.speed = 1.0f;
				scPreview.layer_id = scoreContext.selectedLayer;
				scPreview.interpolation = edit.speedChangeInterpolation;
				scPreview.speedAddition = edit.timeSkipLate;
				drawSpeedChangeNote(scPreview, hoverTint, 0, 0, true, true);
			}
			break;
		}

		case TimelineMode::InsertFlickLeft:
			drawNote(inputNotes.flickLeft, hoverTint, 0, 0, true, true);
			break;

		case TimelineMode::InsertFlickRight:
			drawNote(inputNotes.flickRight, hoverTint, 0, 0, true, true);
			break;

		case TimelineMode::InsertFlickUp:
			drawNote(inputNotes.flickUp, hoverTint, 0, 0, true, true);
			break;

		case TimelineMode::InsertFlickDown:
			drawNote(inputNotes.flickDown, hoverTint, 0, 0, true, true);
			break;

		default:
			drawNote(inputNotes.tap, hoverTint, 0, 0, true, true);
			break;
		}
	}

	void ScoreEditorTimeline::executeInput(const EditArgs& edit)
	{
		scoreContext.showAllLayers = false;
		switch (currentMode)
		{
		case TimelineMode::InsertTap:
			insertTap(edit);
			break;

		case TimelineMode::InsertFlickLeft:
			insertFlickLeft(edit);
			break;

		case TimelineMode::InsertFlickRight:
			insertFlickRight(edit);
			break;

		case TimelineMode::InsertFlickUp:
			insertFlickUp(edit);
			break;

		case TimelineMode::InsertFlickDown:
			insertFlickDown(edit);
			break;

		case TimelineMode::InsertHoldStart:
			insertingHold = true;
			inputNotes.holdEnd = inputNotes.holdStart;
			inputNotes.holdEnd.setType(NoteType::HoldEnd);
			if (inputNotes.holdEnd.earlyWindowShortenType == ShortenToWindowType::Good)
			{
				inputNotes.holdEnd.earlyWindowShortenType = ShortenToWindowType::None;
			}
			break;

		case TimelineMode::InsertHoldMid:
		{
			const auto id = findClosestHold(hoverLane, hoverTick);
			if (id != -1)
			{
				insertHoldStep(edit, id);
			}
			else
			{
				scoreContext.clearSelection();
			}
		}
		break;

		case TimelineMode::InsertBPM:
		case TimelineMode::InsertTimeSkip:
		case TimelineMode::InsertTimeSign:
		case TimelineMode::InsertSpeedChange:
		case TimelineMode::InsertHider:
		case TimelineMode::InsertConnectorHider:
			insertEvent(edit);
			break;

		default:
			break;
		}
	}

	int ScoreEditorTimeline::findClosestHold(const int lane, const int tick) const
	{
		const float xt = laneToPosition(lane);
		const float yt = getNoteYPosFromTick(tick);

		int bestHoldID = -1;
		float minDistanceX = 999999.0f;

		auto getHoldPathDistanceX = [this](const Note& n1, const Note& n2, const float x, const float y) -> float
		{
			const auto y1 = getNoteYPosFromTick(n1.tick);
			const auto y2 = getNoteYPosFromTick(n2.tick);

			if (!isWithinRange(y, y1, y2))
			{
				return 999999.0f;
			}

			const auto xStart1 = laneToPosition(n1.lane);
			const auto xStart2 = laneToPosition(n1.lane + n1.width);
			const auto xEnd1 = laneToPosition(n2.lane);
			const auto xEnd2 = laneToPosition(n2.lane + n2.width);

			const auto xmid1 = std::midpoint(xStart1, xStart2);
			const auto xmid2 = std::midpoint(xEnd1, xEnd2);

			if (n1.lane == n2.lane)
			{
				if (isWithinRange(x, xmid1 - config.timelineWidth * 3, xmid1 + config.timelineWidth * 2))
				{
					return std::abs(x - xmid1);
				}
			}
			else
			{
				const auto slope = (y1 - y2) / (xmid1 - xmid2);
				const auto n = y1 - slope * xmid1;
				const auto x_connector = (y - n) / slope;

				if (isWithinRange(x, x_connector - config.timelineWidth * 3, x_connector + config.timelineWidth * 2))
				{
					return std::abs(x - x_connector);
				}
			}

			return 999999.0f;
		};

		for (const auto& [id, hold] : scoreContext.score.holdNotes)
		{
			auto startIt = scoreContext.score.notes.find(hold.hold_start.ID);
			auto endIt = scoreContext.score.notes.find(hold.hold_end.ID);
			if (startIt == scoreContext.score.notes.end() || endIt == scoreContext.score.notes.end())
			{
				continue;
			}
			const Note& start = startIt->second;
			const Note& end = endIt->second;

			// Don't allow hold mid placement below a hold start
			if (start.tick >= tick)
			{
				continue;
			}

			// Don't allow hold mid placement on the same tick as a hold end
			if (end.tick == tick)
			{
				continue;
			}

			// Do not take skip steps into account
			int s1{ -1 }; // This is the index of the previous non skipped mid
			int s2{ -1 }; // This is the index of the next non skipped mid
			while (++s2 < hold.steps.size())
			{
				if (hold.steps[s2].step_type != HoldStepType::Skip &&
				    scoreContext.score.notes.find(hold.steps[s2].ID) != scoreContext.score.notes.end())
				{
					break;
				}
			}

			if (isArrayIndexInBounds(s2, hold.steps))
			{
				// Getting here means we found a non-skip step
				const Note& stepNote2 = scoreContext.score.notes.at(hold.steps[s2].ID);
				if ((scoreContext.showAllLayers || start.layer_id == scoreContext.selectedLayer ||
				     stepNote2.layer_id == scoreContext.selectedLayer) &&
				    stepNote2.tick > tick)
				{
					float dist = getHoldPathDistanceX(start, stepNote2, xt, yt);
					if (dist < minDistanceX)
					{
						minDistanceX = dist;
						bestHoldID = id;
					}
				}

				s1 = s2;
				while (++s2 < hold.steps.size())
				{
					if (hold.steps[s2].step_type != HoldStepType::Skip &&
					    scoreContext.score.notes.find(hold.steps[s2].ID) != scoreContext.score.notes.end())
					{
						const Note& m1 = scoreContext.score.notes.at(hold.steps[s1].ID);
						const Note& m2 = scoreContext.score.notes.at(hold.steps[s2].ID);
						if ((scoreContext.showAllLayers ||
						     m1.layer_id == scoreContext.selectedLayer ||
						     m2.layer_id == scoreContext.selectedLayer) &&
						    m1.tick < tick && m2.tick > tick)
						{
							float dist = getHoldPathDistanceX(m1, m2, xt, yt);
							if (dist < minDistanceX)
							{
								minDistanceX = dist;
								bestHoldID = id;
							}
						}

						s1 = s2;
					}
				}

				const int nextId = hold.steps[s1].ID;
				auto nextIt = scoreContext.score.notes.find(nextId);
				if (nextIt != scoreContext.score.notes.end())
				{
					const Note& nextNote = nextIt->second;
					if ((scoreContext.showAllLayers || start.layer_id == scoreContext.selectedLayer ||
					     nextNote.layer_id == scoreContext.selectedLayer) &&
					    nextNote.tick < tick)
					{
						float dist = getHoldPathDistanceX(nextNote, end, xt, yt);
						if (dist < minDistanceX)
						{
							minDistanceX = dist;
							bestHoldID = id;
						}
					}
				}
			}
			else
			{
				// Hold consists of only skip steps or no steps at all
				if ((scoreContext.showAllLayers || start.layer_id == scoreContext.selectedLayer ||
				     end.layer_id == scoreContext.selectedLayer))
				{
					float dist = getHoldPathDistanceX(start, end, xt, yt);
					if (dist < minDistanceX)
					{
						minDistanceX = dist;
						bestHoldID = id;
					}
				}
			}
		}

		if (bestHoldID != -1)
		{
			return bestHoldID;
		}

		// The mid is not placed between any start/stop, check if we can extend a hold note below
		// Make a sorted list of distances and their associated notes
		std::map<float, std::vector<int>> distancesList;
		for (const auto& [id, hold] : scoreContext.score.holdNotes)
		{
			auto endIt = scoreContext.score.notes.find(hold.hold_end.ID);
			if (endIt == scoreContext.score.notes.end())
			{
				continue;
			}
			const Note& end = endIt->second;

			if (end.tick >= tick ||
			    tick - end.tick > TICKS_PER_BEAT * config.hold_extension_max_measure_count)
			{
				continue;
			}

			const auto tickDistance =
			    tick -
			    end.tick; // This will always be positive because we're only considering holds below
			const auto beatDistance = tickDistance / static_cast<float>(TICKS_PER_BEAT);
			const auto laneDistance = std::abs(lane - end.lane);
			const auto weightedDistance = laneDistance * config.hold_extension_lane_weight / 2 +
			                              beatDistance * config.hold_extension_beat_weight;
			distancesList[weightedDistance].emplace_back(id);
		}

		if (!distancesList.size())
		{
			return -1;
		}

		// The first element is naturally the one corresponding to the closest hold(s)
		const auto& closestDistance = distancesList.cbegin()->second;
		if (closestDistance.size() == 1)
		{
			// This is the ideal case where the algorithm finds only one closest hold
			return closestDistance[0];
		}
		else
		{
			// Multiple holds are evaluated as being at the same distance from the mid
			// Re-evaluate the distances by enforcing 100% weights both horizontally and vertically
			// in order to break the tie
			std::map<float, std::vector<int>> distancesListForManyClosest;
			for (const auto& [id, hold] : scoreContext.score.holdNotes)
			{
				// Re-evaluate only for the closest holds
				if (std::find(closestDistance.cbegin(), closestDistance.cend(), id) ==
				    closestDistance.cend())
				{
					continue;
				}

				auto endIt = scoreContext.score.notes.find(hold.hold_end.ID);
				if (endIt == scoreContext.score.notes.end())
				{
					continue;
				}
				const Note& end = endIt->second;

				const auto tickDistance = tick - end.tick;
				const auto laneDistance = lane - end.lane;
				const auto weightedDistance = laneDistance * .5f + tickDistance;
				distancesListForManyClosest[weightedDistance].emplace_back(id);
			}

			// The first element is naturally the one corresponding to the closest hold
			const auto& closestDistanceForManyClosest =
			    distancesListForManyClosest.cbegin()->second;
			if (closestDistanceForManyClosest.size() == 1)
			{
				// This is the ideal case where the algorithm finds only one closest hold
				return closestDistanceForManyClosest[0];
			}
			else
			{
				// There are still multiple holds evaluated as being at the same distance from the
				// mid We're simply taking the first one, too, in this case, in lack of a better tie
				// breaker
				return closestDistanceForManyClosest[0];
			}
		}

		return -1;
	}

	bool ScoreEditorTimeline::isMouseInHoldPath(const Note& n1, const Note& n2, const float x,
	                                            const float y) const
	{
		const auto y1 = getNoteYPosFromTick(n1.tick);
		const auto y2 = getNoteYPosFromTick(n2.tick);

		// Make sure that the hold mid is between both ends of the path
		if (!isWithinRange(y, y1, y2))
		{
			return false;
		}

		const auto xStart1 = laneToPosition(n1.lane);
		const auto xStart2 = laneToPosition(n1.lane + n1.width);
		const auto xEnd1 = laneToPosition(n2.lane);
		const auto xEnd2 = laneToPosition(n2.lane + n2.width);

		// Take the middle of the starting note
		const auto xmid1 = std::midpoint(xStart1, xStart2);

		// Take the middle of the ending note
		const auto xmid2 = std::midpoint(xEnd1, xEnd2);

		if (n1.lane == n2.lane)
		{
			// Vertical hold
			return isWithinRange(x, xmid1 - config.timelineWidth * 3,
			                     xmid1 + config.timelineWidth * 2);
		}

		// Tilted hold
		const auto slope = (y1 - y2) / (xmid1 - xmid2);
		const auto n = y1 - slope * xmid1;
		const auto x_connector = (y - n) / slope;

		return isWithinRange(x, x_connector - config.timelineWidth * 3,
		                     x_connector + config.timelineWidth * 2);
	}

	bool ScoreEditorTimeline::noteControl(Note& note, const ImVec2& pos, const ImVec2& sz,
	                                      const char* const id, const ImGuiMouseCursor cursor)
	{
		// Do not process notes if the cursor is outside of the timeline
		// This fixes UI buttons conflicting with note "buttons"
		if (!mouseInTimeline && !isHoldingNote)
		{
			return false;
		}

		// Do not allow editing notes during playback
		if (playing)
		{
			return false;
		}

		const float minLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
		const float maxLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

		ImGui::SetCursorScreenPos(pos);

		// This defines the area in which the hand cursor shall be displayed
		ImGui::InvisibleButton(id, sz);

		// Note hovered
		if (mouseInTimeline && ImGui::IsItemHovered() && !dragging)
		{
			ImGui::SetMouseCursor(cursor);
		}

		// Note clicked
		if (ImGui::IsItemActivated())
		{
			prevUpdateScore = scoreContext.score;
			ctrlMousePos = mousePos;
			holdLane = hoverLane;
			holdTick = hoverTick;
		}

		// Holding note
		if (ImGui::IsItemActive())
		{
			ImGui::SetMouseCursor(cursor);
			isHoldingNote = true;
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			{
				if (!isMovingNote)
				{
					prevUpdateScore = scoreContext.score;
					dragStart = mousePos;
					isMovingNote = true;
				}
				return true;
			}
			// If the note was moved and it had the overlap marker displayed, re-evaluate it
			note.overlapWarnShown = false;
		}

		// Note released
		if (ImGui::IsItemDeactivated())
		{
			const auto& io = ImGui::GetIO();
			bool noChange = false;
			const auto it = scoreContext.score.notes.find(note.ID);
			if (it != scoreContext.score.notes.end())
			{
				noChange = noteTransformOrigin.isSame(it->second);
			}

			if (noChange && !isMovingNote && !io.KeyCtrl && !io.KeyAlt)
			{
				scoreContext.selectedNotes.clear();
				scoreContext.selectedSpeedChanges.clear();
				scoreContext.selectedTimeSkips.clear();
				scoreContext.selectedHiders.clear();

				scoreContext.selectedNotes.insert(note.ID);
			}

			isHoldingNote = false;
			holdingNote = 0;

			if (!noChange)
			{
				updateHolds();

				scoreContext.pushHistory("Moved note", prevUpdateScore, scoreContext.score);
			}
		}

		return false;
	}

	void ScoreEditorTimeline::updateNote(Note& note)
	{
		if (!(scoreContext.showAllLayers || scoreContext.selectedLayer == note.layer_id))
		{
			return;
		}

		const float minLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
		const float maxLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

		const auto btnPosY =
		    position.y - tickToPosition(note.tick) + visualOffset - (notesHeight * 0.5f);
		const auto btnPosX = laneToPosition(note.lane) + position.x - 2.0f;

		const ImVec2 pos{ btnPosX, btnPosY };
		const ImVec2 noteSz{ laneToPosition(note.lane + note.width) + position.x + 2.0f - btnPosX,
			                 notesHeight };

		const auto& io = ImGui::GetIO();
		if (ImGui::IsMouseHoveringRect(pos, pos + noteSz, false) && mouseInTimeline)
		{
			isHoveringNote = true;

			const auto noteYDistance =
			    std::abs((btnPosY + notesHeight / 2 - visualOffset - position.y) - mousePos.y);
			if (noteYDistance < minNoteYDistance || io.KeyCtrl)
			{
				minNoteYDistance = noteYDistance;
				hoveredNoteID = note.ID;
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !UI::isAnyPopupOpen())
				{
					if (!io.KeyCtrl && !io.KeyAlt && !scoreContext.isNoteSelected(note))
					{
						scoreContext.selectedNotes.clear();
						scoreContext.selectedSpeedChanges.clear();
						scoreContext.selectedTimeSkips.clear();
						scoreContext.selectedHiders.clear();
					}

					if (io.KeyCtrl)
					{
						if (scoreContext.isNoteSelected(note))
						{
							scoreContext.selectedNotes.erase(note.ID);
						}
						else
						{
							scoreContext.selectedNotes.insert(note.ID);
						}
					}
					else
					{
						scoreContext.selectedNotes.insert(note.ID);
					}

					if (scoreContext.isNoteSelected(note))
					{
						holdingNote = note.ID;
						noteTransformOrigin = NoteTransform::fromNote(note);
					}
				}
			}
		}

		ImGui::PushID(IO::formatString("note_%d", note.ID).c_str());
		if (noteControl(note, pos, noteSz, "note_btn", ImGuiMouseCursor_Hand))
		{
			if (isMovingNote)
			{

				const float laneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
				const float snappedLaneOffset = std::round(laneOffset);
				const int tickDiff = snapTickFromPos(-mousePos.y) - snapTickFromPos(-dragStart.y);

				float minLaneOffset = -9999.0f;
				float maxLaneOffset = 9999.0f;
				const float minModifierLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
				const float maxModifierLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					float minL = minLane - n.lane;
					float maxL = (maxLane - n.width + 1) - n.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					float minL = minModifierLane - sc.lane;
					float maxL = (maxModifierLane - sc.width + 1) - sc.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					float minL = minModifierLane - ts.lane;
					float maxL = (maxModifierLane - ts.width + 1) - ts.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					float minL = minModifierLane - h.lane;
					float maxL = (maxModifierLane - h.width + 1) - h.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}

				int minTickDiff = -999999;
				bool hasLayerStart = false;
				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					minTickDiff = std::max(minTickDiff, -n.tick);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					minTickDiff = std::max(minTickDiff, -sc.tick);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					minTickDiff = std::max(minTickDiff, -ts.tick);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					minTickDiff = std::max(minTickDiff, -h.tick);
				}

				const float effectiveLaneOffset = std::clamp(snappedLaneOffset, minLaneOffset, maxLaneOffset);
				const int effectiveTickDiff = hasLayerStart ? 0 : std::max(tickDiff, minTickDiff);

				if (true) // ALWAYS update during dragging, so dragging back to 0,0 resets the position
				{
					switch (snapMode)
					{
					case SnapMode::Relative:
					{
						for (const auto id : scoreContext.selectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							n.lane = std::clamp(prevN.lane + effectiveLaneOffset, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(prevN.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							sc.lane = std::clamp(prevSC.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(prevSC.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							ts.lane = std::clamp(prevTS.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(prevTS.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							h.lane = std::clamp(prevH.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - h.width + 1);
							h.tick = std::max(prevH.tick + effectiveTickDiff, 0);
						}
						break;
					}
					case SnapMode::Absolute:
					{
						const auto prevNoteIt = prevUpdateScore.notes.find(note.ID);
						if (prevNoteIt != prevUpdateScore.notes.end())
						{
							const auto grabbingNoteTick = prevNoteIt->second.tick;
							const auto grabbingNoteTickSnapped =
							    roundTickDown(grabbingNoteTick + effectiveTickDiff, division);
							const auto actualDiff = effectiveTickDiff == 0 ? 0 : (grabbingNoteTickSnapped - grabbingNoteTick);

							const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
							const float grabbingPrevLane = prevNoteIt->second.lane;
							const float grabbingTargetLane = std::round(grabbingPrevLane + rawLaneOffset);
							const float actualLaneShift = std::clamp(grabbingTargetLane - grabbingPrevLane, minLaneOffset, maxLaneOffset);

							for (const auto id : scoreContext.selectedNotes)
							{
								const auto curIt = scoreContext.score.notes.find(id);
								const auto prevIt = prevUpdateScore.notes.find(id);
								if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
									continue;
								Note& n = curIt->second;
								const Note& prevN = prevIt->second;
								n.lane = std::clamp(prevN.lane + actualLaneShift, minLane,
								                    maxLane - n.width + 1);
								n.tick = std::max(prevN.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedSpeedChanges)
							{
								const auto curIt = scoreContext.score.speedChanges.find(id);
								const auto prevIt = prevUpdateScore.speedChanges.find(id);
								if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
									continue;
								SpeedChange& sc = curIt->second;
								const SpeedChange& prevSC = prevIt->second;
								sc.lane = std::clamp(prevSC.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - sc.width + 1);
								sc.tick = std::max(prevSC.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedTimeSkips)
							{
								const auto curIt = scoreContext.score.timeSkips.find(id);
								const auto prevIt = prevUpdateScore.timeSkips.find(id);
								if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
									continue;
								TimeSkip& ts = curIt->second;
								const TimeSkip& prevTS = prevIt->second;
								ts.lane = std::clamp(prevTS.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - ts.width + 1);
								ts.tick = std::max(prevTS.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedHiders)
							{
								const auto curIt = scoreContext.score.hiders.find(id);
								const auto prevIt = prevUpdateScore.hiders.find(id);
								if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
									continue;
								Hider& h = curIt->second;
								const Hider& prevH = prevIt->second;
								h.lane = std::clamp(prevH.lane + actualLaneShift, minModifierLane,
								                    maxModifierLane - h.width + 1);
								h.tick = std::max(prevH.tick + actualDiff, 0);
							}
						}
						break;
					}
					case SnapMode::IndividualAbsolute:
					{
						const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
						std::vector<int> sortedSelectedNotes;
						for (const auto id : scoreContext.selectedNotes)
						{
							if (prevUpdateScore.notes.find(id) != prevUpdateScore.notes.end())
								sortedSelectedNotes.push_back(id);
						}
						std::sort(sortedSelectedNotes.begin(), sortedSelectedNotes.end(),
						          [this](int a, int b)
						          {
							          return prevUpdateScore.notes.at(a).tick <
							                 prevUpdateScore.notes.at(b).tick;
						          });

						for (const auto id : sortedSelectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							const auto shiftedTick = prevN.tick + effectiveTickDiff;
							const float targetLane = std::round(prevN.lane + rawLaneOffset);
							n.lane = std::clamp(targetLane, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}

						std::vector<int> sortedSelectedSpeedChanges;
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							if (prevUpdateScore.speedChanges.find(id) != prevUpdateScore.speedChanges.end())
								sortedSelectedSpeedChanges.push_back(id);
						}
						std::sort(sortedSelectedSpeedChanges.begin(),
						          sortedSelectedSpeedChanges.end(),
						          [this](int a, int b)
						          {
							          return prevUpdateScore.speedChanges.at(a).tick <
							                 prevUpdateScore.speedChanges.at(b).tick;
						          });

						for (const auto id : sortedSelectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							const auto shiftedTick = prevSC.tick + effectiveTickDiff;
							const float targetLane = std::round(prevSC.lane + rawLaneOffset);
							sc.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}

						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							const auto shiftedTick = prevTS.tick + effectiveTickDiff;
							const float targetLane = std::round(prevTS.lane + rawLaneOffset);
							ts.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}

						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							const auto shiftedTick = prevH.tick + effectiveTickDiff;
							const float targetLane = std::round(prevH.lane + rawLaneOffset);
							h.lane = std::clamp(targetLane, minModifierLane,
							                    maxModifierLane - h.width + 1);
							h.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						break;
					}
					default:
						throw std::runtime_error("Invalid snap mode (Unreachable)");
					}
				for (const auto id : scoreContext.getHoldsFromSelection())
				{
					auto holdIt = scoreContext.score.holdNotes.find(id);
					if (holdIt == scoreContext.score.holdNotes.end())
						continue;

					const auto& hold = holdIt->second;
					auto startIt = scoreContext.score.notes.find(hold.hold_start.ID);
					auto endIt = scoreContext.score.notes.find(hold.hold_end.ID);
					if (startIt == scoreContext.score.notes.end() || endIt == scoreContext.score.notes.end())
						continue;

					Note& startNote = startIt->second;
					Note& endNote = endIt->second;

					int minSkipTick = std::numeric_limits<int>::max();
					int maxSkipTick = std::numeric_limits<int>::min();
					bool hasSkip = false;

					for (const auto& step : hold.steps)
					{
						auto stepIt = scoreContext.score.notes.find(step.ID);
						if (stepIt != scoreContext.score.notes.end() && stepIt->second.getStepType() == HoldStepType::Skip)
						{
							hasSkip = true;
							Note& skipNote = stepIt->second;
							skipNote.tick = std::clamp(skipNote.tick, startNote.tick, endNote.tick);
							minSkipTick = std::min(minSkipTick, skipNote.tick);
							maxSkipTick = std::max(maxSkipTick, skipNote.tick);
						}
					}

					if (hasSkip)
					{
						if (startNote.tick > minSkipTick)
						{
							startNote.tick = minSkipTick;
						}
						if (endNote.tick < maxSkipTick)
						{
							endNote.tick = maxSkipTick;
						}
					}

					scoreContext.normalizeHold(id);
				}
			}
		}
	}

		if (ImGui::IsItemDeactivated())
		{
			isMovingNote = false;
		}

		ImGui::PopID();
	}

	bool ScoreEditorTimeline::speedChangeNoteControl(SpeedChange& speedChange, const ImVec2& pos,
	                                                 const ImVec2& sz, const char* const id,
	                                                 const ImGuiMouseCursor cursor, EditArgs& edit)
	{
		if (!mouseInTimeline && !isHoldingNote)
		{
			return false;
		}

		if (playing)
		{
			return false;
		}

		ImGui::SetCursorScreenPos(pos);
		ImGui::InvisibleButton(id, sz);

		if (ImGui::IsItemHovered() && !dragging)
		{
			ImGui::SetMouseCursor(cursor);
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				eventEdit.editIndex = speedChange.ID;
				eventEdit.editSpeedChange = speedChange.speed;
				eventEdit.editInterpolation = speedChange.interpolation;
				eventEdit.editSpeedAddition = speedChange.speedAddition;
				eventEdit.editEventType = EventType::SpeedChange;
				isHoldingNote = false;
				isMovingNote = false;
				holdingNote = 0;
				ImGui::ClearActiveID();
				ImGui::PopID();
				ImGui::OpenPopup("edit_event");
				ImGui::PushID(IO::formatString("sc_%d", speedChange.ID).c_str());
				return false;
			}
		}

		if (ImGui::IsItemDeactivated())
		{
			const auto& io = ImGui::GetIO();
			bool noChange = false;
			const auto it = scoreContext.score.speedChanges.find(speedChange.ID);
			if (it != scoreContext.score.speedChanges.end())
			{
				noChange = noteTransformOrigin.tick == it->second.tick &&
				           noteTransformOrigin.lane == it->second.lane &&
				           noteTransformOrigin.width == it->second.width;
			}

			if (noChange && !isMovingNote && !io.KeyCtrl && !io.KeyAlt)
			{
				scoreContext.selectedNotes.clear();
				scoreContext.selectedSpeedChanges.clear();
				scoreContext.selectedTimeSkips.clear();
				scoreContext.selectedHiders.clear();

				scoreContext.selectedSpeedChanges.insert(speedChange.ID);
			}

			isHoldingNote = false;
			holdingNote = 0;

			if (!noChange && !UI::isAnyPopupOpen())
			{
				scoreContext.pushHistory("Moved speed change", prevUpdateScore, scoreContext.score);
			}
		}

		if (ImGui::IsItemActive() && !UI::isAnyPopupOpen())
		{
			ImGui::SetMouseCursor(cursor);
			isHoldingNote = true;

			const auto& io = ImGui::GetIO();
			float speedDiff = 0.0f;
			if (ImGui::IsKeyPressed(ImGuiKey_W, true)) speedDiff = 1.0f;
			else if (ImGui::IsKeyPressed(ImGuiKey_S, true)) speedDiff = -1.0f;
			else if (ImGui::IsKeyPressed(ImGuiKey_D, true)) speedDiff = 0.1f;
			else if (ImGui::IsKeyPressed(ImGuiKey_A, true)) speedDiff = -0.1f;
			else if (io.MouseWheel != 0 && io.KeyShift) speedDiff = io.MouseWheel > 0 ? 0.1f : -0.1f;

			if (speedDiff != 0.0f)
			{
				Score prev = scoreContext.score;
				bool edited = false;

				if (scoreContext.selectedSpeedChanges.find(speedChange.ID) != scoreContext.selectedSpeedChanges.end())
				{
					for (int id : scoreContext.selectedSpeedChanges)
					{
						const auto it = scoreContext.score.speedChanges.find(id);
						if (it != scoreContext.score.speedChanges.end())
						{
							it->second.speed += speedDiff;
							it->second.speed = std::round(it->second.speed * 1000.0f) / 1000.0f;
							if (std::abs(it->second.speed) < 1e-6f) it->second.speed = 0.0f;
							edited = true;
						}
					}
				}
				else
				{
					const auto it = scoreContext.score.speedChanges.find(speedChange.ID);
					if (it != scoreContext.score.speedChanges.end())
					{
						it->second.speed += speedDiff;
						it->second.speed = std::round(it->second.speed * 1000.0f) / 1000.0f;
						if (std::abs(it->second.speed) < 1e-6f) it->second.speed = 0.0f;
						edited = true;
					}
				}

				if (edited)
				{
					scoreContext.pushHistory("Change speed changes", prev, scoreContext.score);
					const auto it = scoreContext.score.speedChanges.find(speedChange.ID);
					if (it != scoreContext.score.speedChanges.end())
						edit.speedChangeValue = it->second.speed;
				}
			}

			if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			{
				if (!isMovingNote)
				{
					prevUpdateScore = scoreContext.score;
					dragStart = mousePos;
					isMovingNote = true;
				}
				return true;
			}
		}

		return false;
	}

	void ScoreEditorTimeline::updateSpeedChange(SpeedChange& speedChange, EditArgs& edit)
	{
		if (!(scoreContext.showAllLayers || scoreContext.selectedLayer == speedChange.layer_id))
			return;

		const float minLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
		const float maxLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

		const float spriteSize = laneWidth * 1.75f;
		const float hitboxHeight = notesHeight;
		const float btnPosY =
		    position.y - tickToPosition(speedChange.tick) + visualOffset - (hitboxHeight * 0.5f);
		float btnPosX = laneToPosition(speedChange.lane) + position.x - 2.0f;
		float hitboxWidth = laneToPosition(speedChange.lane + speedChange.width) -
		                    laneToPosition(speedChange.lane) + 4.0f;

		const ImVec2 pos{ btnPosX, btnPosY };
		const ImVec2 noteSz{ hitboxWidth, hitboxHeight };

		const auto& io = ImGui::GetIO();
		if (ImGui::IsMouseHoveringRect(pos, pos + noteSz, false) && mouseInTimeline)
		{
			isHoveringNote = true;

			const auto noteYDistance =
			    std::abs((btnPosY + notesHeight / 2 - visualOffset - position.y) - mousePos.y);
			if (noteYDistance < minNoteYDistance || io.KeyCtrl)
			{
				minNoteYDistance = noteYDistance;
				hoveredNoteID = -speedChange.ID - 2;

				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !UI::isAnyPopupOpen())
				{
					if (!io.KeyCtrl && !io.KeyAlt && scoreContext.selectedSpeedChanges.find(speedChange.ID) == scoreContext.selectedSpeedChanges.end())
					{
						scoreContext.selectedNotes.clear();
						scoreContext.selectedSpeedChanges.clear();
						scoreContext.selectedTimeSkips.clear();
						scoreContext.selectedHiders.clear();
					}

					if (io.KeyCtrl)
					{
						if (scoreContext.selectedSpeedChanges.find(speedChange.ID) !=
							scoreContext.selectedSpeedChanges.end())
						{
							scoreContext.selectedSpeedChanges.erase(speedChange.ID);
						}
						else
						{
							scoreContext.selectedSpeedChanges.insert(speedChange.ID);
						}
					}
					else
					{
						scoreContext.selectedSpeedChanges.insert(speedChange.ID);
					}

					if (scoreContext.selectedSpeedChanges.find(speedChange.ID) !=
						scoreContext.selectedSpeedChanges.end())
					{
						holdingNote = speedChange.ID;
						Note TransformProxy;
						TransformProxy.tick = speedChange.tick;
						TransformProxy.lane = speedChange.lane;
						TransformProxy.width = speedChange.width;
						noteTransformOrigin = NoteTransform::fromNote(TransformProxy);
					}
				}
			}
		}

		ImGui::PushID(IO::formatString("sc_%d", speedChange.ID).c_str());
		if (speedChangeNoteControl(speedChange, pos, noteSz, "speedChange_btn",
		                           ImGuiMouseCursor_Hand, edit))
		{
			if (isMovingNote)
			{

				const float laneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
				const float snappedLaneOffset = std::round(laneOffset);
				const int tickDiff = snapTickFromPos(-mousePos.y) - snapTickFromPos(-dragStart.y);

				const float minModifierLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
				const float maxModifierLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

				float minLaneOffset = -9999.0f;
				float maxLaneOffset = 9999.0f;
				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					float minL = minLane - n.lane;
					float maxL = (maxLane - n.width + 1) - n.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					float minL = minModifierLane - sc.lane;
					float maxL = (maxModifierLane - sc.width + 1) - sc.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					float minL = minModifierLane - ts.lane;
					float maxL = (maxModifierLane - ts.width + 1) - ts.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					float minL = minModifierLane - h.lane;
					float maxL = (maxModifierLane - h.width + 1) - h.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}

				int minTickDiff = -999999;
				bool hasLayerStart = false;
				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					minTickDiff = std::max(minTickDiff, -n.tick);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					minTickDiff = std::max(minTickDiff, -sc.tick);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					minTickDiff = std::max(minTickDiff, -ts.tick);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					minTickDiff = std::max(minTickDiff, -h.tick);
				}

				const float effectiveLaneOffset = std::clamp(snappedLaneOffset, minLaneOffset, maxLaneOffset);
				const int effectiveTickDiff = hasLayerStart ? 0 : std::max(tickDiff, minTickDiff);

				if (true) // ALWAYS update during dragging, so dragging back to 0,0 resets the position
				{
					switch (snapMode)
					{
					case SnapMode::Relative:
					{
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							sc.lane = std::clamp(prevSC.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(prevSC.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							n.lane = std::clamp(prevN.lane + effectiveLaneOffset, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(prevN.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							ts.lane = std::clamp(prevTS.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(prevTS.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							h.lane = std::clamp(prevH.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - h.width + 1);
							h.tick = std::max(prevH.tick + effectiveTickDiff, 0);
						}
						break;
					}
					case SnapMode::Absolute:
					{
						const auto prevSCIt = prevUpdateScore.speedChanges.find(speedChange.ID);
						if (prevSCIt != prevUpdateScore.speedChanges.end())
						{
							const auto grabbingTick = prevSCIt->second.tick;
							const auto grabbingTickSnapped =
							    roundTickDown(grabbingTick + effectiveTickDiff, division);
							const auto actualDiff = effectiveTickDiff == 0 ? 0 : (grabbingTickSnapped - grabbingTick);

							const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
							const float grabbingPrevLane = prevSCIt->second.lane;
							const float grabbingTargetLane = std::round(grabbingPrevLane + rawLaneOffset);
							const float actualLaneShift = std::clamp(grabbingTargetLane - grabbingPrevLane, minLaneOffset, maxLaneOffset);

							for (const auto id : scoreContext.selectedSpeedChanges)
							{
								const auto curIt = scoreContext.score.speedChanges.find(id);
								const auto prevIt = prevUpdateScore.speedChanges.find(id);
								if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
									continue;
								SpeedChange& sc = curIt->second;
								const SpeedChange& prevSC = prevIt->second;
								sc.lane = std::clamp(prevSC.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - sc.width + 1);
								sc.tick = std::max(prevSC.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedNotes)
							{
								const auto curIt = scoreContext.score.notes.find(id);
								const auto prevIt = prevUpdateScore.notes.find(id);
								if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
									continue;
								Note& n = curIt->second;
								const Note& prevN = prevIt->second;
								n.lane = std::clamp(prevN.lane + actualLaneShift, minLane,
								                    maxLane - n.width + 1);
								n.tick = std::max(prevN.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedTimeSkips)
							{
								const auto curIt = scoreContext.score.timeSkips.find(id);
								const auto prevIt = prevUpdateScore.timeSkips.find(id);
								if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
									continue;
								TimeSkip& ts = curIt->second;
								const TimeSkip& prevTS = prevIt->second;
								ts.lane = std::clamp(prevTS.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - ts.width + 1);
								ts.tick = std::max(prevTS.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedHiders)
							{
								const auto curIt = scoreContext.score.hiders.find(id);
								const auto prevIt = prevUpdateScore.hiders.find(id);
								if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
									continue;
								Hider& h = curIt->second;
								const Hider& prevH = prevIt->second;
								h.lane = std::clamp(prevH.lane + actualLaneShift, minModifierLane,
								                    maxModifierLane - h.width + 1);
								h.tick = std::max(prevH.tick + actualDiff, 0);
							}
						}
						break;
					}
					case SnapMode::IndividualAbsolute:
					{
						const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
						std::vector<int> sortedSelectedSpeedChanges;
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							if (prevUpdateScore.speedChanges.find(id) != prevUpdateScore.speedChanges.end())
								sortedSelectedSpeedChanges.push_back(id);
						}
						std::sort(sortedSelectedSpeedChanges.begin(),
						          sortedSelectedSpeedChanges.end(),
						          [this](int a, int b)
						          {
							          return prevUpdateScore.speedChanges.at(a).tick <
							                 prevUpdateScore.speedChanges.at(b).tick;
						          });

						for (const auto id : sortedSelectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							const auto shiftedTick = prevSC.tick + effectiveTickDiff;
							const float targetLane = std::round(prevSC.lane + rawLaneOffset);
							sc.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}

						std::vector<int> sortedSelectedNotes;
						for (const auto id : scoreContext.selectedNotes)
						{
							if (prevUpdateScore.notes.find(id) != prevUpdateScore.notes.end())
								sortedSelectedNotes.push_back(id);
						}
						std::sort(sortedSelectedNotes.begin(), sortedSelectedNotes.end(),
						          [this](int a, int b)
						          {
							          return prevUpdateScore.notes.at(a).tick <
							                 prevUpdateScore.notes.at(b).tick;
						          });

						for (const auto id : sortedSelectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							const auto shiftedTick = prevN.tick + effectiveTickDiff;
							const float targetLane = std::round(prevN.lane + rawLaneOffset);
							n.lane = std::clamp(targetLane, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}

						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							const auto shiftedTick = prevTS.tick + effectiveTickDiff;
							const float targetLane = std::round(prevTS.lane + rawLaneOffset);
							ts.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}

						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							const auto shiftedTick = prevH.tick + effectiveTickDiff;
							const float targetLane = std::round(prevH.lane + rawLaneOffset);
							h.lane = std::clamp(targetLane, minModifierLane,
							                    maxModifierLane - h.width + 1);
							h.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						break;
					}
					default:
						break;
					}
				}
			}
		}

		if (ImGui::IsItemDeactivated())
		{
			isMovingNote = false;
		}

		ImGui::PopID();
	}

	void ScoreEditorTimeline::drawHoldCurve(const Note& n1, const Note& n2, const Color& tint_,
	                                        const int offsetTick, const int offsetLane,
	                                        const float startAlpha, const float endAlpha,
	                                        const int selectedLayer, CustomSoundEffect connectorSfx,
	                                        bool isPreview)
	{
		auto tint = tint_;

		const char* texName = "timeline_hold_connector";
		if (connectorSfx == CustomSoundEffect::Alt2)
			texName = "timeline_hold_connector_alt2";
		else if (connectorSfx == CustomSoundEffect::Alt3)
			texName = "timeline_hold_connector_alt3";
		else if (connectorSfx == CustomSoundEffect::Alt4)
			texName = "timeline_hold_connector_alt4";
		else if (connectorSfx == CustomSoundEffect::Mute)
			texName = "timeline_hold_connector_mute";

		const auto pathTex = std::ranges::find(std::as_const(ResourceManager::app_textures),
		                                       texName, &Texture::getName);

		if (pathTex == ResourceManager::app_textures.cend())
		{
			return;
		}

		const int sprIndex = 0;
		if (!isArrayIndexInBounds(sprIndex, pathTex->sprites))
		{
			return;
		}

		const auto& spr = pathTex->sprites[sprIndex];

		const float startX1 = laneToPosition(n1.lane + offsetLane);
		const float startX2 = laneToPosition(n1.lane + n1.width + offsetLane);
		const float startY = getNoteYPosFromTick(n1.tick + offsetTick);

		const float endX1 = laneToPosition(n2.lane + offsetLane);
		const float endX2 = laneToPosition(n2.lane + n2.width + offsetLane);
		const float endY = getNoteYPosFromTick(n2.tick + offsetTick);

		const int left = spr.getX() + HOLD_CUTOFF_X;
		const int right = spr.getX() + spr.getWidth() - HOLD_CUTOFF_X;

		const float steps = std::max(5.f, std::ceilf(abs((endY - startY)) / 10));
		for (int y = 0; y < steps; ++y)
		{
			const float percent1 = y / steps;
			const float percent2 = (y + 1) / steps;

			const auto xl1 = std::lerp(startX1, endX1, percent1) - 2;
			const auto xr1 = std::lerp(startX2, endX2, percent1) + 2;
			const auto y1 = std::lerp(startY, endY, percent1);
			const auto y2 = std::lerp(startY, endY, percent2);
			const auto xl2 = std::lerp(startX1, endX1, percent2) - 2;
			const auto xr2 = std::lerp(startX2, endX2, percent2) + 2;

			const int baseZ = isPreview ? 80 : 0;
			const auto z =
			    baseZ + ((selectedLayer == -1 || ((y < steps / 2) ? n1 : n2).layer_id == selectedLayer)
			        ? 10
			        : 0);

			if (y2 <= 0)
			{
				continue;
			}

			// rest of hold no longer visible
			if (y1 > size.y + size.y + position.y + 100)
			{
				break;
			}

			auto localTint =
			    selectedLayer == -1
			        ? currentLayerTint
			        : Color::lerp(n1.layer_id == selectedLayer ? currentLayerTint : otherLayerTint,
			                      n2.layer_id == selectedLayer ? currentLayerTint : otherLayerTint,
			                      percent1);

			localTint.a = tint.a * std::lerp(0.7f, 1.0f, std::lerp(startAlpha, endAlpha, percent1));

			Vector2 p1{ xl1, y1 };
			Vector2 p2{ xl1 + HOLD_SLICE_SIZE, y1 };
			Vector2 p3{ xl2, y2 };
			Vector2 p4{ xl2 + HOLD_SLICE_SIZE, y2 };

			scoreRenderer->drawQuad(p1, p2, p3, p4, *pathTex, left, left + HOLD_SLICE_WIDTH,
			                        spr.getY(), spr.getY() + spr.getHeight(), localTint, z);

			p1.x = xl1 + HOLD_SLICE_SIZE;
			p2.x = xr1 - HOLD_SLICE_SIZE;
			p3.x = xl2 + HOLD_SLICE_SIZE;
			p4.x = xr2 - HOLD_SLICE_SIZE;

			scoreRenderer->drawQuad(p1, p2, p3, p4, *pathTex, left + HOLD_SLICE_WIDTH,
			                        right - HOLD_SLICE_WIDTH, spr.getY(),
			                        spr.getY() + spr.getHeight(), localTint, z);

			p1.x = xr1 - HOLD_SLICE_SIZE;
			p2.x = xr1;
			p3.x = xr2 - HOLD_SLICE_SIZE;
			p4.x = xr2;

			scoreRenderer->drawQuad(p1, p2, p3, p4, *pathTex, right - HOLD_SLICE_WIDTH, right,
			                        spr.getY(), spr.getY() + spr.getHeight(), localTint, z);
		}
	}

	void ScoreEditorTimeline::drawHoldNote(std::unordered_map<int, Note>& notes,
	                                       const HoldNote& hold_note, const Color& tint_,
	                                       const int selectedLayer, const int offsetTicks,
	                                       const int offsetLane, bool drawNotes, bool drawConnectors,
	                                       bool isPreview)
	{
		auto startIt = notes.find(hold_note.hold_start.ID);
		auto endIt = notes.find(hold_note.hold_end.ID);
		if (startIt == notes.end() || endIt == notes.end())
		{
			return;
		}

		auto& holdStart = startIt->second;
		auto& holdEnd = endIt->second;
		const auto holdHeight = abs(holdEnd.tick - holdStart.tick);
		auto tint = tint_;

		CustomSoundEffect previewConnSfx = holdStart.connectorSfx;

		Color connectorTint = tint_;
		if (previewConnSfx == CustomSoundEffect::Alt2)
		{
			connectorTint = Color(1.0f, 0.5f, 0.0f, tint_.a);
		}
		else if (previewConnSfx == CustomSoundEffect::Alt3)
		{
			connectorTint = Color(0.0f, 0.75f, 0.75f, tint_.a);
		}
		else if (previewConnSfx == CustomSoundEffect::Alt4)
		{
			connectorTint = Color(0.5f, 0.0f, 0.5f, tint_.a);
		}
		else if (previewConnSfx == CustomSoundEffect::Mute)
		{
			connectorTint = Color(1.0f, 0.0f, 0.0f, tint_.a);
		}

		if (drawConnectors)
		{
			// Collect all valid note IDs in this hold
			std::vector<int> nodeIDs;
			if (notes.find(hold_note.hold_start.ID) != notes.end())
				nodeIDs.push_back(hold_note.hold_start.ID);
			for (const auto& step : hold_note.steps)
			{
				if (notes.find(step.ID) != notes.end())
					nodeIDs.push_back(step.ID);
			}
			if (notes.find(hold_note.hold_end.ID) != notes.end())
				nodeIDs.push_back(hold_note.hold_end.ID);

			// Sort by tick ascending (and lane if tick is same)
			std::stable_sort(nodeIDs.begin(), nodeIDs.end(), [&notes](int a, int b) {
				const auto itA = notes.find(a);
				const auto itB = notes.find(b);
				if (itA == notes.end() || itB == notes.end()) return false;
				const auto& nA = itA->second;
				const auto& nB = itB->second;
				return nA.tick == nB.tick ? nA.lane < nB.lane : nA.tick < nB.tick;
			});

			auto getSegmentTint = [](CustomSoundEffect connSfx, Color baseTint) -> Color
			{
				if (connSfx == CustomSoundEffect::Alt2)
					return Color(1.0f, 0.5f, 0.0f, baseTint.a);
				else if (connSfx == CustomSoundEffect::Alt3)
					return Color(0.0f, 0.75f, 0.75f, baseTint.a);
				else if (connSfx == CustomSoundEffect::Alt4)
					return Color(0.5f, 0.0f, 0.5f, baseTint.a);
				else if (connSfx == CustomSoundEffect::Mute)
					return Color(1.0f, 0.0f, 0.0f, baseTint.a);
				return baseTint;
			};

			auto getEffectiveNote = [this, &notes, &hold_note](const Note& n) -> Note
			{
				if (n.getStepType() == HoldStepType::Skip)
				{
					Note copy = n;
					const auto [holdNoteBelow, holdNoteAbove] =
					    n.getNonSkippedHoldStepNeighbours(hold_note, notes);

					if (holdNoteBelow.has_value() && holdNoteAbove.has_value())
					{
						const float ySelf = tickToPosition(n.tick);
						const float yBelow = tickToPosition(holdNoteBelow.value().get().tick);
						const float yAbove = tickToPosition(holdNoteAbove.value().get().tick);
						const float ratio = (yAbove == yBelow) ? 0.0f : ((ySelf - yBelow) / (yAbove - yBelow));

						copy.lane = std::lerp(holdNoteBelow.value().get().lane,
						                      holdNoteAbove.value().get().lane, ratio);
						copy.width = std::lerp(holdNoteBelow.value().get().width,
						                       holdNoteAbove.value().get().width, ratio);
					}
					return copy;
				}
				return n;
			};

			for (size_t i = 0; i + 1 < nodeIDs.size(); ++i)
			{
				const Note& raw_n1 = notes.find(nodeIDs[i])->second;
				const Note& raw_n2 = notes.find(nodeIDs[i + 1])->second;

				Note n1 = getEffectiveNote(raw_n1);
				Note n2 = getEffectiveNote(raw_n2);

				CustomSoundEffect segmentSfx = n2.connectorSfx;
				Color segmentTint = getSegmentTint(segmentSfx, tint_);

				drawHoldCurve(n1, n2, segmentTint, offsetTicks, offsetLane, 1, 1,
				              selectedLayer, segmentSfx, isPreview);
			}
		}

		if (drawNotes)
		{
			if (hold_note.steps.size())
			{
				static constexpr auto isSkipStep = [](const HoldStep& step)
				{ return step.step_type == HoldStepType::Skip; };

				int s1 = -1;
				int s2 = 1;

				// Draw the (visible) hold mids
				for (int i = 0; i < hold_note.steps.size(); ++i)
				{
					auto midIt = notes.find(hold_note.steps[i].ID);
					if (midIt == notes.end())
					{
						continue;
					}
					auto& holdMid = midIt->second;

					// Find first non-skipped step
					s2 = std::distance(hold_note.steps.cbegin(),
					                   std::find_if(hold_note.steps.cbegin() + std::max(s2, i),
					                                hold_note.steps.cend(), std::not_fn(isSkipStep)));

					if (isNoteVisible(holdMid, offsetTicks))
					{
						// Notes on a hold can be on different layers
						if (selectedLayer != -1)
						{
							tint = holdMid.layer_id != selectedLayer ? otherLayerTint : tint_;
						}

						drawNote(holdMid, tint, offsetTicks, offsetLane,
						         selectedLayer == -1 || holdMid.layer_id == selectedLayer, isPreview);
					} // End of management of visible notes

					// Update first interpolation point
					if (hold_note.steps[i].step_type != HoldStepType::Skip)
					{
						s1 = i;
					}
				} // End of loop over the hold steps
			}

			// Draw the hold start and end
			const std::array<std::reference_wrapper<Note>, 2> holdEdges = { holdStart, holdEnd };
			for (auto& holdEdge : holdEdges)
			{
				// Notes on a hold can be on different layers
				if (selectedLayer != -1)
				{
					tint = holdEdge.get().layer_id != selectedLayer ? otherLayerTint : tint_;
				}

				drawNote(holdEdge, tint, offsetTicks, offsetLane,
				         selectedLayer == -1 || holdEdge.get().layer_id == selectedLayer, isPreview);
			}
		}
	}

	void ScoreEditorTimeline::drawNote(Note& note, const Color& tint_, const int offsetTick,
	                                   const int offsetLane, const bool isOnSelectedLayer,
	                                   bool isPreview) const
	{
		if (!isNoteVisible(note, offsetTick))
		{
			return;
		}

		Color tint = tint_;

		Vector2 notePosition{ laneToPosition(note.lane + offsetLane),
			                  getNoteYPosFromTick(note.tick + offsetTick) };

		const int baseZ = isPreview ? 90 : (isOnSelectedLayer ? 70 : 30);
		const auto z = baseZ + (int)ZIndex::Note;

		if (note.getStepType() == HoldStepType::Skip)
		{
			// Draw the skipped hold mid marker at the placement point
			scoreRenderer->drawSprite({ notePosition.x - laneWidth / 3 - 2, notePosition.y },
			                          { 1.75f * laneWidth, 1.75f * laneWidth },
			                          "timeline_hold_step_skipped", tint, z + 1);

			// Set the display lane of the skipped hold step
			const auto& holdsMap = isPreview ? scoreContext.pasteData.holds : scoreContext.score.holdNotes;
			const auto& notesMap = isPreview ? scoreContext.pasteData.notes : scoreContext.score.notes;
			const auto holdIt = holdsMap.find(note.parentID);
			if (holdIt != holdsMap.end())
			{
				const auto [holdNoteBelow, holdNoteAbove] =
				    note.getNonSkippedHoldStepNeighbours(holdIt->second, notesMap);

				if (holdNoteBelow.has_value() && holdNoteAbove.has_value())
				{
					const float ySelf = tickToPosition(note.tick);
					const float yBelow = tickToPosition(holdNoteBelow.value().get().tick);
					const float yAbove = tickToPosition(holdNoteAbove.value().get().tick);
					const float ratio = (yAbove == yBelow) ? 0.0f : ((ySelf - yBelow) / (yAbove - yBelow));

					// The note itself is drawn at the interpolation point not at the placement point
					// Hence, all subsequent note decorations will be positioned relative to the
					// interpolation point
					notePosition.x =
					    std::lerp(laneToPosition(holdNoteBelow.value().get().lane + offsetLane),
					              laneToPosition(holdNoteAbove.value().get().lane + offsetLane), ratio);

					// Store the lane of the interpolated position of the note for overlapping detection
					// purposes
					note.skip_lane = positionToLane(notePosition.x);
				}
			}
		}

		// Draw the note itself
		scoreRenderer->drawSprite({ notePosition.x - laneWidth / 3 - 2, notePosition.y },
		                          { 1.75f * laneWidth, 1.75f * laneWidth },
		                          note.getNoteTexture().getName(), tint, z);

		if (note.customSoundEffect != CustomSoundEffect::Default)
		{
			const char* sfxTex = note.customSoundEffect == CustomSoundEffect::Alt2   ? "SFX_Alt2"
			                     : note.customSoundEffect == CustomSoundEffect::Alt3 ? "SFX_Alt3"
			                     : note.customSoundEffect == CustomSoundEffect::Alt4 ? "SFX_Alt4"
			                                                                         : "SFX_Mute";

			scoreRenderer->drawSprite(
			    { notePosition.x + laneWidth * 0.6f, notePosition.y + laneWidth * 0.4f },
			    { laneWidth * 0.5f, laneWidth * 0.5f }, sfxTex, tint, z + 1);
		}

		if (note.marker > 0)
		{
			const char* markerTex = note.marker == 1   ? "timeline_mistake_comment"
			                        : note.marker == 2 ? "timeline_question_comment"
			                                           : "timeline_info_comment";

			scoreRenderer->drawSprite(
			    { notePosition.x - laneWidth * 0.01f, notePosition.y + laneWidth * 0.4f },
			    { laneWidth * 0.35f, laneWidth * 0.35f }, markerTex, tint, z + 1);
		}

		if (!note.hasLine)
		{
			const char* simlineTex = note.isSimlineDefault(scoreContext.score.holdNotes)
			                             ? "simline_disabled"
			                             : "simline_enabled";

			scoreRenderer->drawSprite(
			    { notePosition.x - laneWidth * 0.25f, notePosition.y - laneWidth * 0.35f },
			    { laneWidth * 0.65f, laneWidth * 0.65f }, simlineTex, tint, z + 1);
		}

		// Note with a shorten early window
		const auto textureName =
		    note.earlyWindowShortenType == ShortenToWindowType::Perfect ? "early_perfect"
		    : note.earlyWindowShortenType == ShortenToWindowType::Great ? "early_great"
		    : note.earlyWindowShortenType == ShortenToWindowType::Good  ? "early_good"
		                                                                : "";

		scoreRenderer->drawSprite(notePosition, { laneWidth, 1.5f * laneWidth }, textureName, tint,
		                          z + 1);

		if (drawHitBoxes && note.getStepType() != HoldStepType::Hidden &&
		    scoreContext.isNoteSelected(note))
		{
			const auto textureName =
			    note.earlyWindowShortenType == ShortenToWindowType::Perfect ? "hitbox_early_perfect"
			    : note.earlyWindowShortenType == ShortenToWindowType::Great ? "hitbox_early_great"
			    : note.earlyWindowShortenType == ShortenToWindowType::Good ||
			            ((note.isHoldMid(scoreContext.score.holdNotes) ||
			              note.isHoldEnd(scoreContext.score.holdNotes)) &&
			             !note.isFlick())
			        ? "hitbox_early_good"
			        : "hitbox_early_bad";
			const auto& activeTempo = getTempoAt(note.tick, scoreContext.score.tempoChanges);
			scoreRenderer->drawSprite(
			    { notePosition.x - 1.3f * laneWidth, notePosition.y },
			    { 3.6f * laneWidth,
			      48.0f * zoom }, // The hitbox covers the note + 90% of the lane width on each side
			    textureName, tint, z - 1);
		}

		if (config.drawNoteOverlapWarnGlow && note.ID >= 0 && note.getStepType() != HoldStepType::Hidden &&
		    !scoreContext.pasteData.pasting && !isPreview &&
		    scoreContext.score.notes.find(note.ID) != scoreContext.score.notes.end())
		{
			const auto thisNoteHoldType = note.getStepType();
			const auto thisNoteLane =
			    thisNoteHoldType == HoldStepType::Skip ? note.skip_lane : note.lane;

			const auto overlappingSpeedChange = std::ranges::find_if(
			    scoreContext.score.speedChanges,
			    [&note, thisNoteLane](const auto& otherSpeedChange)
			    {
				    const auto& sc = otherSpeedChange.second;
				    return sc.tick == note.tick && sc.lane == thisNoteLane;
			    });
			const auto overlappingTimeSkip = std::ranges::find_if(
			    scoreContext.score.timeSkips,
			    [&note, thisNoteLane](const auto& otherTimeSkip)
			    {
				    const auto& ts = otherTimeSkip.second;
				    return ts.tick == note.tick && ts.lane == thisNoteLane;
			    });
			const auto overlappingHider = std::ranges::find_if(
			    scoreContext.score.hiders,
			    [&note, thisNoteLane](const auto& otherHider)
			    {
				    const auto& h = otherHider.second;
				    return h.tick == note.tick && h.lane == thisNoteLane;
			    });
			const auto overlappingNote = std::ranges::find_if(
			    scoreContext.score.notes,
			    [&note, thisNoteLane](const auto& otherNote)
			    {
				    const auto otherNoteHoldType = otherNote.second.getStepType();
				    const auto otherNoteLane = otherNoteHoldType == HoldStepType::Skip
				                                   ? otherNote.second.skip_lane
				                                   : otherNote.second.lane;

				    return note.ID >= 0 && otherNote.first != note.ID && otherNoteLane == thisNoteLane &&
				           otherNote.second.tick == note.tick &&
				           otherNoteHoldType != HoldStepType::Hidden;
			    });

			if (overlappingNote != scoreContext.score.notes.cend() ||
			    overlappingSpeedChange != scoreContext.score.speedChanges.cend() ||
			    overlappingTimeSkip != scoreContext.score.timeSkips.cend() ||
			    overlappingHider != scoreContext.score.hiders.cend())
			{
				int roundedLane = std::round(thisNoteLane);
				if (drawnOverlapPositions.find({note.tick, roundedLane}) == drawnOverlapPositions.end())
				{
					drawnOverlapPositions.insert({note.tick, roundedLane});
					scoreRenderer->drawSprite({ notePosition.x - 1.3f * laneWidth, notePosition.y },
					                          { laneWidth * 3.5f, laneWidth * 3.5f },
					                          "note_overlap_warn", tint, z - 1);
				}
			}
		} // Draw the overlap glow

		if (note.sublayer_id)
		{
			scoreRenderer->drawSprite(
			    { notePosition.x + laneWidth / 1.5f, notePosition.y - laneWidth / 2 },
			    { laneWidth / 3, laneWidth / 2.5f }, "note_grouped_marker", tint, z);
		}
	}

	ScoreEditorTimeline::EaseState
	ScoreEditorTimeline::getSpeedChangeEaseState(const SpeedChange& sc) const
	{
		const SpeedChange* prev = nullptr;
		const SpeedChange* next = nullptr;

		for (const auto& [id, other] : scoreContext.score.speedChanges)
		{
			if (other.ID == sc.ID)
				continue;
			if (other.layer_id == sc.layer_id && other.sublayer_id == sc.sublayer_id && other.speedAddition == sc.speedAddition)
			{
				if (other.tick < sc.tick || (other.tick == sc.tick && other.lane < sc.lane))
				{
					if (!prev || other.tick > prev->tick ||
					    (other.tick == prev->tick && other.lane > prev->lane))
						prev = &other;
				}
				else if (other.tick > sc.tick || (other.tick == sc.tick && other.lane > sc.lane))
				{
					if (!next || other.tick < next->tick ||
					    (other.tick == next->tick && other.lane < next->lane))
						next = &other;
				}
			}
		}

		bool interpolatesFromPrev = prev && prev->interpolation;
		bool interpolatesToNext = sc.interpolation;

		if (interpolatesFromPrev && interpolatesToNext)
			return EaseState::Mid;
		if (interpolatesFromPrev && !interpolatesToNext)
			return EaseState::End;
		if (!interpolatesFromPrev && interpolatesToNext)
			return EaseState::Start;
		return EaseState::None;
	}

	float ScoreEditorTimeline::getHiderOpacityAt(const int tick, bool isConnector, const int selectedLayer) const
	{
		std::vector<Hider> currentLayerHiders;
		for (const auto &[i, h] : scoreContext.score.hiders)
		{
			if (selectedLayer != -1 && h.layer_id != selectedLayer)
			{
				continue;
			}
			if (h.sublayer_id != 0)
			{
				continue;
			}
			if (h.isConnector != isConnector)
			{
				continue;
			}
			currentLayerHiders.push_back(h);
		}

		float initOpacity = 100.0f;
		if (selectedLayer >= 0 && selectedLayer < scoreContext.score.layers.size())
		{
			initOpacity = 100.0f;
		}

		if (currentLayerHiders.empty())
		{
			return initOpacity;
		}

		std::ranges::sort(currentLayerHiders, [](const auto &a, const auto &b) {
			return a.tick < b.tick;
		});

		const Hider *curr = nullptr;
		const Hider *next = nullptr;
		for (size_t i = 0; i < currentLayerHiders.size(); ++i)
		{
			if (currentLayerHiders[i].tick <= tick)
			{
				curr = &currentLayerHiders[i];
				if (i + 1 < currentLayerHiders.size())
				{
					next = &currentLayerHiders[i + 1];
				}
				else
				{
					next = nullptr;
				}
			}
		}

		if (!curr)
		{
			if (currentLayerHiders[0].tick > tick)
			{
				if (currentLayerHiders[0].interpolation)
				{
					float ratio = (float)tick / (float)currentLayerHiders[0].tick;
					return std::lerp(initOpacity, (float)currentLayerHiders[0].opacity, std::clamp(ratio, 0.0f, 1.0f));
				}
				return initOpacity;
			}
			return currentLayerHiders[0].opacity;
		}

		if (curr->interpolation && next)
		{
			float ratio = (float)(tick - curr->tick) / (float)(next->tick - curr->tick);
			return std::lerp((float)curr->opacity, (float)next->opacity, ratio);
		}

		return curr->opacity;
	}

	const char* ScoreEditorTimeline::getHiderTextureName(const Hider& hider) const
	{
		const Hider* prev = nullptr;
		const Hider* next = nullptr;

		for (const auto& [_, other] : scoreContext.score.hiders)
		{
			if (other.layer_id == hider.layer_id && other.sublayer_id == hider.sublayer_id &&
			    other.isConnector == hider.isConnector && other.opacityMultiplication == hider.opacityMultiplication)
			{
				if (other.ID == hider.ID)
					continue;

				if (other.tick < hider.tick || (other.tick == hider.tick && other.lane < hider.lane))
				{
					if (!prev || other.tick > prev->tick || (other.tick == prev->tick && other.lane > prev->lane))
						prev = &other;
				}
				else if (other.tick > hider.tick || (other.tick == hider.tick && other.lane > hider.lane))
				{
					if (!next || other.tick < next->tick || (other.tick == next->tick && other.lane < next->lane))
						next = &other;
				}
			}
		}

		bool interpolatesFromPrev = prev && prev->interpolation;
		bool interpolatesToNext = hider.interpolation;

		if (interpolatesFromPrev && interpolatesToNext)
		{
			if (hider.opacity < 0)
				return hider.isConnector ? "hider_connector_mid_neg" : "hider_note_mid_neg";
			else
				return hider.isConnector ? "hider_connector_mid" : "hider_note_mid";
		}
		else if (interpolatesFromPrev && !interpolatesToNext)
		{
			if (hider.opacity < 0)
				return hider.isConnector ? "hider_connector_end_neg" : "hider_note_end_neg";
			else
				return hider.isConnector ? "hider_connector_end" : "hider_note_end";
		}
		else if (!interpolatesFromPrev && interpolatesToNext)
		{
			if (hider.opacity < 0)
				return hider.isConnector ? "hider_connector_start_neg" : "hider_note_start_neg";
			else
				return hider.isConnector ? "hider_connector_start" : "hider_note_start";
		}
		else
		{
			if (hider.opacity < 0)
				return hider.isConnector ? "hider_connector_neg" : "hider_note_neg";
			else
				return hider.isConnector ? "hider_connector" : "hider_note";
		}
	}

	void ScoreEditorTimeline::drawSpeedChangeNote(const SpeedChange& speedChange, const Color& tint,
	                                              const int offsetTick, const int offsetLane,
	                                              const bool isOnSelectedLayer, bool isPreview) const
	{
		Vector2 notePosition{ laneToPosition(speedChange.lane + offsetLane),
			                  getNoteYPosFromTick(speedChange.tick + offsetTick) };
		if (notePosition.y < 0.f || notePosition.y > size.y + position.y + 100.f)
			return; // Visibility check

		const int baseZ = isPreview ? 90 : (isOnSelectedLayer ? 70 : 30);
		const auto z = baseZ + (int)ZIndex::Note;

		bool pos = speedChange.speed >= 0;
		const char* texName = "speed_change_positive";
		switch (getSpeedChangeEaseState(speedChange))
		{
		case EaseState::None:
			texName = pos ? "speed_change_positive" : "speed_change_negative";
			break;
		case EaseState::Start:
			texName = pos ? "speed_change_positive_ease_start" : "speed_change_negative_ease_start";
			break;
		case EaseState::Mid:
			texName = pos ? "speed_change_positive_ease_mid" : "speed_change_negative_ease_mid";
			break;
		case EaseState::End:
			texName = pos ? "speed_change_positive_ease_end" : "speed_change_negative_ease_end";
			break;
		}

		float actualWidth =
		    laneToPosition(speedChange.lane + speedChange.width) - laneToPosition(speedChange.lane);
		float drawX = notePosition.x;

		float spriteSize = laneWidth * 1.75f;
		scoreRenderer->drawSprite(
		    { drawX + actualWidth * 0.5f - spriteSize * 0.5f, notePosition.y },
		    { spriteSize, spriteSize }, texName, tint, z);

		if (speedChange.sublayer_id)
		{
			scoreRenderer->drawSprite(
			    { drawX + actualWidth - laneWidth / 6.0f, notePosition.y - laneWidth / 2 },
			    { laneWidth / 3.0f, laneWidth / 2.5f }, "note_grouped_marker", tint, z);
		}

		if (speedChange.speedAddition)
		{
			float badgeSize = laneWidth * 0.33f;
			float badgeX = drawX + actualWidth * 0.5f + laneWidth * 0.40f;
			float badgeY = notePosition.y - laneWidth * 0.12f;
			scoreRenderer->drawSprite(
			    { badgeX, badgeY },
			    { badgeSize, badgeSize }, "timeline_speed_addition", tint, z + 1);
		}

		if (speedChange.marker > 0)
		{
			const char* markerTex = speedChange.marker == 1   ? "timeline_mistake_comment"
			                        : speedChange.marker == 2 ? "timeline_question_comment"
			                                                  : "timeline_info_comment";

			float markerSize = laneWidth * 0.35f;
			float markerX = drawX + actualWidth * 0.5f - spriteSize * 0.5f + laneWidth * 0.1f;
			float markerY = notePosition.y + spriteSize * 0.5f - laneWidth * 0.1f;
			scoreRenderer->drawSprite({ markerX, markerY }, { markerSize, markerSize },
			                          markerTex, tint, z + 1);
		}

		bool isAdditiveOutsideSublayer = (speedChange.speedAddition && speedChange.sublayer_id == 0);
		bool isOverlapping = false;
		if (config.drawNoteOverlapWarnGlow && speedChange.ID >= 0 && !scoreContext.pasteData.pasting && !isPreview)
		{
			const auto overlappingNote = std::ranges::find_if(
			    scoreContext.score.notes,
			    [&speedChange](const auto& otherNote)
			    {
				    const auto otherNoteHoldType = otherNote.second.getStepType();
				    const auto otherNoteLane = otherNoteHoldType == HoldStepType::Skip ? otherNote.second.skip_lane : otherNote.second.lane;
				    return otherNote.second.tick == speedChange.tick && otherNoteLane == speedChange.lane && otherNoteHoldType != HoldStepType::Hidden;
			    });
			const auto overlappingSpeedChange = std::ranges::find_if(
			    scoreContext.score.speedChanges,
			    [&speedChange](const auto& otherSpeedChange)
			    {
				    const auto& other = otherSpeedChange.second;
				    return other.ID != speedChange.ID &&
				           other.tick == speedChange.tick && other.lane == speedChange.lane;
			    });
			const auto overlappingTimeSkip = std::ranges::find_if(
			    scoreContext.score.timeSkips,
			    [&speedChange](const auto& otherTimeSkip)
			    {
				    const auto& other = otherTimeSkip.second;
				    return other.tick == speedChange.tick && other.lane == speedChange.lane;
			    });
			const auto overlappingHider = std::ranges::find_if(
			    scoreContext.score.hiders,
			    [&speedChange](const auto& otherHider)
			    {
				    const auto& other = otherHider.second;
				    return other.tick == speedChange.tick && other.lane == speedChange.lane;
			    });
			isOverlapping = (overlappingNote != scoreContext.score.notes.cend() ||
			                 overlappingSpeedChange != scoreContext.score.speedChanges.cend() ||
			                 overlappingTimeSkip != scoreContext.score.timeSkips.cend() ||
			                 overlappingHider != scoreContext.score.hiders.cend());
		}

		if ((isAdditiveOutsideSublayer || isOverlapping) && speedChange.ID >= 0 && !scoreContext.pasteData.pasting && !isPreview)
		{
			int roundedLane = std::round(speedChange.lane);
			if (drawnOverlapPositions.find({speedChange.tick, roundedLane}) == drawnOverlapPositions.end())
			{
				drawnOverlapPositions.insert({speedChange.tick, roundedLane});
				scoreRenderer->drawSprite(
				    { drawX + actualWidth * 0.5f - laneWidth * 1.75f, notePosition.y },
				    { laneWidth * 3.5f, laneWidth * 3.5f }, "note_overlap_warn", tint, z - 1);
			}
		}
	}

	void ScoreEditorTimeline::drawSpeedChangeText(const SpeedChange& speedChange,
	                                              const int offsetTick, const int offsetLane) const
	{
		float yPos = getNoteYPosFromTick(speedChange.tick + offsetTick);
		if (yPos < position.y || yPos > position.y + size.y)
			return;

		float actualWidth = laneToPosition(speedChange.lane + speedChange.width) - laneToPosition(speedChange.lane);
		float drawX = laneToPosition(speedChange.lane + offsetLane);

		std::string speedStr = IO::formatString("%.2f", std::abs(speedChange.speed));
		size_t dotPos = speedStr.find('.');
		std::string intPart = (dotPos != std::string::npos) ? speedStr.substr(0, dotPos) : speedStr;
		std::string fracPart = (dotPos != std::string::npos) ? speedStr.substr(dotPos + 1) : "";

		ImFont* font = ImGui::GetFont();
		float largeSize = laneWidth * 0.55f;
		float smallSize = laneWidth * 0.35f;

		ImVec2 intSize = font->CalcTextSizeA(largeSize, FLT_MAX, 0.0f, intPart.c_str());
		ImVec2 fracSize = font->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, fracPart.c_str());

		float spacing = 1.0f;
		float totalWidth = intSize.x + spacing + fracSize.x;

		float centerScreenX = position.x + drawX + actualWidth * 0.5f;
		float centerScreenY = position.y - tickToPosition(speedChange.tick + offsetTick) + visualOffset;

		float startX = centerScreenX - totalWidth * 0.5f;
		float intY = centerScreenY - intSize.y * 0.5f;
		float fracY = centerScreenY - intSize.y * 0.45f;

		ImU32 textColor = (speedChange.speed < 0)
		    ? ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, 1.0f))
		    : ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
		
		ImGui::GetWindowDrawList()->AddText(font, largeSize, { startX, intY }, textColor, intPart.c_str());
		ImGui::GetWindowDrawList()->AddText(font, smallSize, { startX + intSize.x + spacing, fracY }, textColor, fracPart.c_str());
	}

	void ScoreEditorTimeline::drawTimeSkipNote(const TimeSkip& timeSkip, const Color& tint,
	                                           const int offsetTick, const int offsetLane,
	                                           const bool isOnSelectedLayer, bool isPreview) const
	{
		Vector2 notePosition{ laneToPosition(timeSkip.lane + offsetLane),
			                  getNoteYPosFromTick(timeSkip.tick + offsetTick) };
		if (notePosition.y < 0.f || notePosition.y > size.y + position.y + 100.f)
			return;

		const int baseZ = isPreview ? 90 : (isOnSelectedLayer ? 70 : 30);
		const auto z = baseZ + (int)ZIndex::Note;

		bool pos = timeSkip.skip >= 0;
		const char* texName = pos
			? (timeSkip.speedProduct ? "skip_pos_curr" : "skip_pos_1x")
			: (timeSkip.speedProduct ? "skip_neg_curr" : "skip_neg_1x");

		float actualWidth = laneToPosition(timeSkip.lane + timeSkip.width) - laneToPosition(timeSkip.lane);
		float drawX = notePosition.x;

		float spriteSize = laneWidth * 1.75f;
		scoreRenderer->drawSprite(
		    { drawX + actualWidth * 0.5f - spriteSize * 0.5f, notePosition.y },
		    { spriteSize, spriteSize }, texName, tint, z);

		if (timeSkip.sublayer_id)
		{
			scoreRenderer->drawSprite(
			    { drawX + actualWidth - laneWidth / 6.0f, notePosition.y - laneWidth / 2 },
			    { laneWidth / 3.0f, laneWidth / 2.5f }, "note_grouped_marker", tint, z);
		}

		if (timeSkip.marker > 0)
		{
			const char* markerTex = timeSkip.marker == 1   ? "timeline_mistake_comment"
			                        : timeSkip.marker == 2 ? "timeline_question_comment"
			                                               : "timeline_info_comment";

			float markerSize = laneWidth * 0.35f;
			float markerX = drawX + actualWidth * 0.5f - spriteSize * 0.5f + laneWidth * 0.1f;
			float markerY = notePosition.y + spriteSize * 0.5f - laneWidth * 0.1f;
			scoreRenderer->drawSprite({ markerX, markerY }, { markerSize, markerSize },
			                          markerTex, tint, z + 1);
		}

		if (timeSkip.late)
		{
			float badgeSize = laneWidth * 0.33f;
			float badgeX = drawX + actualWidth * 0.5f + laneWidth * 0.40f;
			float badgeY = notePosition.y - laneWidth * 0.12f;
			scoreRenderer->drawSprite(
			    { badgeX, badgeY },
			    { badgeSize, badgeSize }, "timeline_timeskip_late", tint, z + 1);
		}

		if (config.drawNoteOverlapWarnGlow && timeSkip.ID >= 0 && !scoreContext.pasteData.pasting && !isPreview)
		{
			const auto overlappingNote = std::ranges::find_if(
			    scoreContext.score.notes,
			    [&timeSkip](const auto& otherNote)
			    {
				    const auto otherNoteHoldType = otherNote.second.getStepType();
				    const auto otherNoteLane = otherNoteHoldType == HoldStepType::Skip ? otherNote.second.skip_lane : otherNote.second.lane;
				    return otherNote.second.tick == timeSkip.tick && otherNoteLane == timeSkip.lane && otherNoteHoldType != HoldStepType::Hidden;
			    });
			const auto overlappingSpeedChange = std::ranges::find_if(
			    scoreContext.score.speedChanges,
			    [&timeSkip](const auto& otherSpeedChange)
			    {
				    const auto& other = otherSpeedChange.second;
				    return other.tick == timeSkip.tick && other.lane == timeSkip.lane;
			    });
			const auto overlappingTimeSkip = std::ranges::find_if(
			    scoreContext.score.timeSkips,
			    [&timeSkip](const auto& otherTimeSkip)
			    {
				    const auto& other = otherTimeSkip.second;
				    return other.ID != timeSkip.ID && other.tick == timeSkip.tick && other.lane == timeSkip.lane;
			    });
			const auto overlappingHider = std::ranges::find_if(
			    scoreContext.score.hiders,
			    [&timeSkip](const auto& otherHider)
			    {
				    const auto& other = otherHider.second;
				    return other.tick == timeSkip.tick && other.lane == timeSkip.lane;
			    });
			if (overlappingNote != scoreContext.score.notes.cend() ||
			    overlappingSpeedChange != scoreContext.score.speedChanges.cend() ||
			    overlappingTimeSkip != scoreContext.score.timeSkips.cend() ||
			    overlappingHider != scoreContext.score.hiders.cend())
			{
				int roundedLane = std::round(timeSkip.lane);
				if (drawnOverlapPositions.find({timeSkip.tick, roundedLane}) == drawnOverlapPositions.end())
				{
					drawnOverlapPositions.insert({timeSkip.tick, roundedLane});
					scoreRenderer->drawSprite(
					    { drawX + actualWidth * 0.5f - laneWidth * 1.75f, notePosition.y },
					    { laneWidth * 3.5f, laneWidth * 3.5f }, "note_overlap_warn", tint, z - 1);
				}
			}
		}
	}

	void ScoreEditorTimeline::drawTimeSkipText(const TimeSkip& timeSkip, const Color& tint,
	                                           const int offsetTick, const int offsetLane,
	                                           const bool isOnSelectedLayer, bool isPreview) const
	{
		float yPos = getNoteYPosFromTick(timeSkip.tick + offsetTick);
		if (yPos < position.y || yPos > position.y + size.y)
			return;

		Vector2 notePosition{ laneToPosition(timeSkip.lane + offsetLane),
			                  yPos };

		float actualWidth = laneToPosition(timeSkip.lane + timeSkip.width) - laneToPosition(timeSkip.lane);
		float drawX = laneToPosition(timeSkip.lane + offsetLane);

		std::string skipStr = IO::formatString("%.2f", std::abs(timeSkip.skip));
		size_t dotPos = skipStr.find('.');
		std::string intPart = (dotPos != std::string::npos) ? skipStr.substr(0, dotPos) : skipStr;
		std::string fracPart = (dotPos != std::string::npos) ? skipStr.substr(dotPos + 1) : "";

		ImFont* font = ImGui::GetFont();
		float largeSize = laneWidth * 0.55f;
		float smallSize = laneWidth * 0.35f;

		ImVec2 intSize = font->CalcTextSizeA(largeSize, FLT_MAX, 0.0f, intPart.c_str());
		ImVec2 fracSize = font->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, fracPart.c_str());

		float spacing = 1.0f;
		float totalWidth = intSize.x + spacing + fracSize.x;

		float centerScreenX = position.x + drawX + actualWidth * 0.5f;
		float centerScreenY = position.y - tickToPosition(timeSkip.tick + offsetTick) + visualOffset;

		float startX = centerScreenX - totalWidth * 0.5f;
		float intY = centerScreenY - intSize.y * 0.5f;
		float fracY = centerScreenY - intSize.y * 0.45f;

		ImU32 textColor = (timeSkip.skip < 0)
		    ? ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, 1.0f))
		    : ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f));

		ImGui::GetWindowDrawList()->AddText(font, largeSize, { startX, intY }, textColor, intPart.c_str());
		ImGui::GetWindowDrawList()->AddText(font, smallSize, { startX + intSize.x + spacing, fracY }, textColor, fracPart.c_str());
	}

	bool ScoreEditorTimeline::timeSkipNoteControl(const TimeSkip& timeSkip, const ImVec2& pos,
	                                              const ImVec2& noteSz, const char* id,
	                                              ImGuiMouseCursor cursor, EditArgs& edit)
	{
		if (!mouseInTimeline && !isHoldingNote)
		{
			return false;
		}

		if (playing)
		{
			return false;
		}

		ImGui::SetCursorScreenPos(pos);
		ImGui::InvisibleButton(id, noteSz);

		if (ImGui::IsItemHovered() && !dragging)
		{
			ImGui::SetMouseCursor(cursor);
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				eventEdit.editIndex = timeSkip.ID;
				eventEdit.editTimeSkip = timeSkip.skip;
				eventEdit.editEventType = EventType::TimeSkip;
				isHoldingNote = false;
				isMovingNote = false;
				holdingNote = 0;
				ImGui::ClearActiveID();
				ImGui::PopID();
				ImGui::OpenPopup("edit_event");
				ImGui::PushID(IO::formatString("ts_%d", timeSkip.ID).c_str());
				return false;
			}
		}

		if (ImGui::IsItemDeactivated())
		{
			const auto& io = ImGui::GetIO();
			bool noChange = false;
			const auto it = scoreContext.score.timeSkips.find(timeSkip.ID);
			if (it != scoreContext.score.timeSkips.end())
			{
				noChange = noteTransformOrigin.tick == it->second.tick &&
				           noteTransformOrigin.lane == it->second.lane &&
				           noteTransformOrigin.width == it->second.width;
			}

			if (noChange && !isMovingNote && !io.KeyCtrl && !io.KeyAlt)
			{
				scoreContext.selectedNotes.clear();
				scoreContext.selectedSpeedChanges.clear();
				scoreContext.selectedTimeSkips.clear();
				scoreContext.selectedHiders.clear();

				scoreContext.selectedTimeSkips.insert(timeSkip.ID);
			}

			isHoldingNote = false;
			holdingNote = 0;

			if (!noChange && !UI::isAnyPopupOpen())
			{
				scoreContext.pushHistory("Moved time skip", prevUpdateScore, scoreContext.score);
			}
		}

		if (ImGui::IsItemActive() && !UI::isAnyPopupOpen())
		{
			ImGui::SetMouseCursor(cursor);
			isHoldingNote = true;

			const auto& io = ImGui::GetIO();
			float skipDiff = 0.0f;
			if (ImGui::IsKeyPressed(ImGuiKey_W, true)) skipDiff = 1.0f;
			else if (ImGui::IsKeyPressed(ImGuiKey_S, true)) skipDiff = -1.0f;
			else if (ImGui::IsKeyPressed(ImGuiKey_D, true)) skipDiff = 0.1f;
			else if (ImGui::IsKeyPressed(ImGuiKey_A, true)) skipDiff = -0.1f;
			else if (io.MouseWheel != 0 && io.KeyShift) skipDiff = io.MouseWheel > 0 ? 0.1f : -0.1f;

			// Value changes via W/S/A/D keys only (Q/Y are handled by the global updateNotes modifier key path)
			if (skipDiff != 0.0f)
			{
				Score prev = scoreContext.score;
				bool edited = false;

				if (scoreContext.selectedTimeSkips.find(timeSkip.ID) != scoreContext.selectedTimeSkips.end())
				{
					for (int tsID : scoreContext.selectedTimeSkips)
					{
						const auto it = scoreContext.score.timeSkips.find(tsID);
						if (it != scoreContext.score.timeSkips.end())
						{
							it->second.skip += skipDiff;
							it->second.skip = std::round(it->second.skip * 1000.0f) / 1000.0f;
							if (std::abs(it->second.skip) < 1e-6f) it->second.skip = 0.0f;
							edited = true;
						}
					}
				}
				else
				{
					const auto it = scoreContext.score.timeSkips.find(timeSkip.ID);
					if (it != scoreContext.score.timeSkips.end())
					{
						it->second.skip += skipDiff;
						it->second.skip = std::round(it->second.skip * 1000.0f) / 1000.0f;
						if (std::abs(it->second.skip) < 1e-6f) it->second.skip = 0.0f;
						edited = true;
					}
				}

				if (edited)
				{
					scoreContext.pushHistory("Change time skip", prev, scoreContext.score);
				}
			}

			if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			{
				if (!isMovingNote)
				{
					prevUpdateScore = scoreContext.score;
					dragStart = mousePos;
					isMovingNote = true;
				}
				return true;
			}
		}

		return false;
	}

	void ScoreEditorTimeline::updateTimeSkip(TimeSkip& timeSkip, EditArgs& edit)
	{
		if (!(scoreContext.showAllLayers || scoreContext.selectedLayer == timeSkip.layer_id))
			return;

		const float minLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
		const float maxLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

		const float spriteSize = laneWidth * 1.75f;
		const float hitboxHeight = notesHeight;
		const float btnPosY =
		    position.y - tickToPosition(timeSkip.tick) + visualOffset - (hitboxHeight * 0.5f);
		float btnPosX = laneToPosition(timeSkip.lane) + position.x - 2.0f;
		float hitboxWidth = laneToPosition(timeSkip.lane + timeSkip.width) -
		                    laneToPosition(timeSkip.lane) + 4.0f;

		const ImVec2 pos{ btnPosX, btnPosY };
		const ImVec2 noteSz{ hitboxWidth, hitboxHeight };

		const auto& io = ImGui::GetIO();
		if (ImGui::IsMouseHoveringRect(pos, pos + noteSz, false) && mouseInTimeline)
		{
			isHoveringNote = true;

			const auto noteYDistance =
			    std::abs((btnPosY + notesHeight / 2 - visualOffset - position.y) - mousePos.y);
			if (noteYDistance < minNoteYDistance || io.KeyCtrl)
			{
				minNoteYDistance = noteYDistance;
				hoveredNoteID = -timeSkip.ID - 10000;

				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !UI::isAnyPopupOpen())
				{
					if (!io.KeyCtrl && !io.KeyAlt && scoreContext.selectedTimeSkips.find(timeSkip.ID) == scoreContext.selectedTimeSkips.end())
					{
						scoreContext.selectedNotes.clear();
						scoreContext.selectedSpeedChanges.clear();
						scoreContext.selectedTimeSkips.clear();
						scoreContext.selectedHiders.clear();
					}

					if (io.KeyCtrl)
					{
						if (scoreContext.selectedTimeSkips.find(timeSkip.ID) !=
							scoreContext.selectedTimeSkips.end())
						{
							scoreContext.selectedTimeSkips.erase(timeSkip.ID);
						}
						else
						{
							scoreContext.selectedTimeSkips.insert(timeSkip.ID);
						}
					}
					else
					{
						scoreContext.selectedTimeSkips.insert(timeSkip.ID);
					}

					if (scoreContext.selectedTimeSkips.find(timeSkip.ID) !=
						scoreContext.selectedTimeSkips.end())
					{
						holdingNote = timeSkip.ID;
						Note TransformProxy;
						TransformProxy.tick = timeSkip.tick;
						TransformProxy.lane = timeSkip.lane;
						TransformProxy.width = timeSkip.width;
						noteTransformOrigin = NoteTransform::fromNote(TransformProxy);
					}
				}
			}
		}

		ImGui::PushID(IO::formatString("ts_%d", timeSkip.ID).c_str());
		if (timeSkipNoteControl(timeSkip, pos, noteSz, "timeSkip_btn",
		                        ImGuiMouseCursor_Hand, edit))
		{
			if (isMovingNote)
			{

				const float laneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
				const float snappedLaneOffset = std::round(laneOffset);
				const int tickDiff = snapTickFromPos(-mousePos.y) - snapTickFromPos(-dragStart.y);
				const float minModifierLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
				const float maxModifierLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

				float minLaneOffset = -9999.0f;
				float maxLaneOffset = 9999.0f;
				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					float minL = minLane - n.lane;
					float maxL = (maxLane - n.width + 1) - n.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					float minL = minModifierLane - sc.lane;
					float maxL = (maxModifierLane - sc.width + 1) - sc.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					float minL = minModifierLane - ts.lane;
					float maxL = (maxModifierLane - ts.width + 1) - ts.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					float minL = minModifierLane - h.lane;
					float maxL = (maxModifierLane - h.width + 1) - h.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}

				int minTickDiff = -999999;
				bool hasLayerStart = false;
				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					minTickDiff = std::max(minTickDiff, -n.tick);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					minTickDiff = std::max(minTickDiff, -sc.tick);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					minTickDiff = std::max(minTickDiff, -ts.tick);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					minTickDiff = std::max(minTickDiff, -h.tick);
				}

				const float effectiveLaneOffset = std::clamp(snappedLaneOffset, minLaneOffset, maxLaneOffset);
				const int effectiveTickDiff = hasLayerStart ? 0 : std::max(tickDiff, minTickDiff);

				if (true)
				{
					switch (snapMode)
					{
					case SnapMode::Relative:
					{
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							sc.lane = std::clamp(prevSC.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(prevSC.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							n.lane = std::clamp(prevN.lane + effectiveLaneOffset, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(prevN.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							ts.lane = std::clamp(prevTS.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(prevTS.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							h.lane = std::clamp(prevH.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - h.width + 1);
							h.tick = std::max(prevH.tick + effectiveTickDiff, 0);
						}
						break;
					}
					case SnapMode::Absolute:
					{
						const auto prevTSIt = prevUpdateScore.timeSkips.find(timeSkip.ID);
						if (prevTSIt != prevUpdateScore.timeSkips.end())
						{
							const auto grabbingTick = prevTSIt->second.tick;
							const auto grabbingTickSnapped =
							    roundTickDown(grabbingTick + effectiveTickDiff, division);
							const auto actualDiff = effectiveTickDiff == 0 ? 0 : (grabbingTickSnapped - grabbingTick);

							const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
							const float grabbingPrevLane = prevTSIt->second.lane;
							const float grabbingTargetLane = std::round(grabbingPrevLane + rawLaneOffset);
							const float actualLaneShift = std::clamp(grabbingTargetLane - grabbingPrevLane, minLaneOffset, maxLaneOffset);

							for (const auto id : scoreContext.selectedSpeedChanges)
							{
								const auto curIt = scoreContext.score.speedChanges.find(id);
								const auto prevIt = prevUpdateScore.speedChanges.find(id);
								if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
									continue;
								SpeedChange& sc = curIt->second;
								const SpeedChange& prevSC = prevIt->second;
								sc.lane = std::clamp(prevSC.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - sc.width + 1);
								sc.tick = std::max(prevSC.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedNotes)
							{
								const auto curIt = scoreContext.score.notes.find(id);
								const auto prevIt = prevUpdateScore.notes.find(id);
								if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
									continue;
								Note& n = curIt->second;
								const Note& prevN = prevIt->second;
								n.lane = std::clamp(prevN.lane + actualLaneShift, minLane,
								                    maxLane - n.width + 1);
								n.tick = std::max(prevN.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedTimeSkips)
							{
								const auto curIt = scoreContext.score.timeSkips.find(id);
								const auto prevIt = prevUpdateScore.timeSkips.find(id);
								if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
									continue;
								TimeSkip& ts = curIt->second;
								const TimeSkip& prevTS = prevIt->second;
								ts.lane = std::clamp(prevTS.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - ts.width + 1);
								ts.tick = std::max(prevTS.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedHiders)
							{
								const auto curIt = scoreContext.score.hiders.find(id);
								const auto prevIt = prevUpdateScore.hiders.find(id);
								if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
									continue;
								Hider& h = curIt->second;
								const Hider& prevH = prevIt->second;
								h.lane = std::clamp(prevH.lane + actualLaneShift, minModifierLane,
								                    maxModifierLane - h.width + 1);
								h.tick = std::max(prevH.tick + actualDiff, 0);
							}
						}
						break;
					}
					case SnapMode::IndividualAbsolute:
					{
						const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
						for (const auto id : scoreContext.selectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							const auto shiftedTick = prevN.tick + effectiveTickDiff;
							const float targetLane = std::round(prevN.lane + rawLaneOffset);
							n.lane = std::clamp(targetLane, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							const auto shiftedTick = prevSC.tick + effectiveTickDiff;
							const float targetLane = std::round(prevSC.lane + rawLaneOffset);
							sc.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							const auto shiftedTick = prevTS.tick + effectiveTickDiff;
							const float targetLane = std::round(prevTS.lane + rawLaneOffset);
							ts.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							const auto shiftedTick = prevH.tick + effectiveTickDiff;
							const float targetLane = std::round(prevH.lane + rawLaneOffset);
							h.lane = std::clamp(targetLane, minModifierLane,
							                    maxModifierLane - h.width + 1);
							h.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						break;
					}
					default:
						break;
					}
				}
			}
		}

		if (ImGui::IsItemDeactivated())
		{
			isMovingNote = false;
		}
		ImGui::PopID();
	}

	void ScoreEditorTimeline::drawStatusbar()
	{
		ImGui::SetCursorPos(
		    ImVec2{ ImGui::GetStyle().WindowPadding.x,
		            size.y + UI::toolbarBtnSize.y + 4 + ImGui::GetStyle().WindowPadding.y });
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ 0.0f, 0.0f, 0.0f, 0.0f });

		if (UI::transparentButton(ICON_FA_BACKWARD, UI::btnSmall, true,
		                          scoreContext.cursorTick > 0 && !playing))
		{
			previousTick(scoreContext);
		}

		ImGui::SameLine();
		if (UI::transparentButton(ICON_FA_STOP, UI::btnSmall, false))
		{
			stopPlaying(scoreContext);
		}

		ImGui::SameLine();
		if (UI::transparentButton(playing ? ICON_FA_PAUSE : ICON_FA_PLAY, UI::btnSmall))
		{
			setPlaying(scoreContext, !playing);
		}

		ImGui::SameLine();
		if (UI::transparentButton(ICON_FA_FORWARD, UI::btnSmall, true, !playing))
		{
			nextTick(scoreContext);
		}

		ImGui::SameLine();
		if (config.metronome)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
		}
		if (UI::transparentButton(ICON_FA_BELL, UI::btnSmall))
		{
			config.metronome = !config.metronome;
		}
		if (config.metronome)
		{
			ImGui::PopStyleColor(2);
		}
		UI::tooltip(getString("metronome"));

		ImGui::PopStyleColor();
		ImGui::SameLine();
		ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
		ImGui::SameLine();
		UI::divisionSelect(getString("division"), division, divisions,
		                   sizeof(divisions) / sizeof(int));

		ImGui::SameLine();
		int snapModeInt = (uint8_t)snapMode;
		ImGui::SetNextItemWidth(125);
		if (UI::inlineSelect(getString("snap_mode"), snapModeInt, snapModes,
		                     (size_t)SnapMode::SnapModeMax))
		{
			snapMode = (SnapMode)snapModeInt;
		}

		static int gotoMeasure = 0;
		bool activated = false;

		ImGui::SameLine();
		ImGui::SetNextItemWidth(50);
		ImGui::InputInt("##goto_measure", &gotoMeasure, 0, 0, ImGuiInputTextFlags_AutoSelectAll);
		activated |= ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
		UI::tooltip(getString("goto_measure"));

		ImGui::SameLine();
		activated |= UI::transparentButton(ICON_FA_ARROW_RIGHT, UI::btnSmall);

		if (activated)
		{
			gotoMeasure = std::max(gotoMeasure, 0);
			scrollTimeline(scoreContext, measureToTicks(gotoMeasure, TICKS_PER_BEAT,
			                                            scoreContext.score.timeSignatures));
		}

		ImGui::SameLine();
		ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
		ImGui::SameLine();
		if (UI::transparentButton(ICON_FA_MINUS, UI::btnSmall, false,
		                          playbackSpeed > MIN_PLAYBACK_SPEED))
		{
			setPlaybackSpeed(playbackSpeed - PLAYBACK_SPEED_CHANGE_STEP);
		}

		ImGui::SameLine();
		UI::transparentButton(
		    IO::formatString("Playback speed: %.0f%%", playbackSpeed * 100).c_str(),
		    ImVec2{ ImGui::CalcTextSize("Playback speed: 0000%").x, UI::btnSmall.y }, false, false);

		ImGui::SameLine();
		if (UI::transparentButton(ICON_FA_PLUS, UI::btnSmall, false,
		                          playbackSpeed < MAX_PLAYBACK_SPEED))
		{
			setPlaybackSpeed(playbackSpeed + PLAYBACK_SPEED_CHANGE_STEP);
		}

		ImGui::SameLine();
		ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
		ImGui::SameLine();

		const auto currentMeasure = accumulateMeasures(scoreContext.cursorTick, TICKS_PER_BEAT,
		                                               scoreContext.score.timeSignatures);
		const auto& ts = scoreContext.score.timeSignatures[findTimeSignature(
		    currentMeasure, scoreContext.score.timeSignatures)];
		const auto& tempo = getTempoAt(scoreContext.cursorTick, scoreContext.score.tempoChanges);
		auto speed = getSpeedAt(scoreContext.cursorTick, scoreContext.score.speedChanges, scoreContext.selectedLayer);
		speed = std::round(speed * 1000.0f) / 1000.0f;
		if (std::abs(speed) < 1e-6f) speed = 0.0f;
		std::string_view currentWaypointName = ""sv;
		for (auto w = scoreContext.score.waypoints.crbegin();
		     w < scoreContext.score.waypoints.crend(); w++)
		{
			if (w->tick <= scoreContext.cursorTick)
			{
				currentWaypointName = w->waypoint_name;
				break;
			}
		}

		const auto rhythmString =
		    IO::formatString("  %02d:%02d:%02d  |  %d/%d  |  %g BPM  |  %gx  |  %s", (int)time / 60,
		                     (int)time % 60, (int)((time - (int)time) * 100), ts.numerator,
		                     ts.denominator, tempo.bpm, speed, currentWaypointName.data());

		float _zoom = zoom;
		int controlWidth = ImGui::GetContentRegionAvail().x -
		                   ImGui::CalcTextSize(rhythmString.c_str()).x - (UI::btnSmall.x * 3);
		if (UI::zoomControl("zoom", _zoom, MIN_ZOOM, 10, std::clamp(controlWidth, 120, 320)))
		{
			setZoom(_zoom);
		}

		ImGui::SameLine();
		ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
		ImGui::SameLine();
		ImGui::Text(rhythmString.c_str());
	}

	void ScoreEditorTimeline::eventEditor(EditArgs& edit)
	{
		ImGui::SetNextWindowSize(ImVec2(250, -1), ImGuiCond_Always);

		// The waypoint editing control needs to be repositioned on creation.
		if (eventEdit.editEventType == EventType::Waypoint &&
		    eventEdit.editIndex < scoreContext.score.waypoints.size() && newWaypointCreated)
		{
			const auto& waypoint = scoreContext.score.waypoints[eventEdit.editIndex];
			ImGui::SetNextWindowPos(
			    ImVec2(waypoint.waypoint_control_position.x, waypoint.waypoint_control_position.y));
		}

		if (ImGui::BeginPopup("edit_event"))
		{
			std::string editLabel{ "edit_" };
			editLabel.append(eventTypes[(int)eventEdit.editEventType]);
			ImGui::Text(getString(editLabel));
			ImGui::Separator();

			if (eventEdit.editEventType == EventType::BPM)
			{
				if (!isArrayIndexInBounds(eventEdit.editIndex, scoreContext.score.tempoChanges))
				{
					ImGui::CloseCurrentPopup();
					ImGui::EndPopup();
					return;
				}

				UI::beginPropertyColumns("bpm");

				Tempo& tempo = scoreContext.score.tempoChanges[eventEdit.editIndex];
				UI::addFloatProperty(getString("bpm"), eventEdit.editBpm, "%g");
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					Score prev = scoreContext.score;
					tempo.bpm = std::clamp(eventEdit.editBpm, MIN_BPM, MAX_BPM);

					scoreContext.pushHistory("Change tempo", prev, scoreContext.score);
				}
				UI::endPropertyColumns();

				// Cannot remove the first tempo change
				if (tempo.tick != 0)
				{
					ImGui::Separator();
					if (ImGui::Button(getString("remove"), ImVec2(-1, UI::btnSmall.y + 2)))
					{
						ImGui::CloseCurrentPopup();
						Score prev = scoreContext.score;
						scoreContext.score.tempoChanges.erase(
						    scoreContext.score.tempoChanges.begin() + eventEdit.editIndex);
						scoreContext.pushHistory("Remove tempo change", prev, scoreContext.score);
					}
				}
			}
			else if (eventEdit.editEventType == EventType::TimeSignature)
			{
				if (scoreContext.score.timeSignatures.find(eventEdit.editIndex) ==
				    scoreContext.score.timeSignatures.end())
				{
					ImGui::CloseCurrentPopup();
					ImGui::EndPopup();
					return;
				}

				UI::beginPropertyColumns("time_signature");
				if (UI::timeSignatureSelect(eventEdit.editTimeSignatureNumerator,
				                            eventEdit.editTimeSignatureDenominator))
				{
					Score prev = scoreContext.score;
					TimeSignature& ts = scoreContext.score.timeSignatures[eventEdit.editIndex];
					ts.numerator =
					    std::ranges::clamp(abs(eventEdit.editTimeSignatureNumerator),
					                       MIN_TIME_SIGNATURE, MAX_TIME_SIGNATURE_NUMERATOR);
					ts.denominator =
					    std::ranges::clamp(abs(eventEdit.editTimeSignatureDenominator),
					                       MIN_TIME_SIGNATURE, MAX_TIME_SIGNATURE_DENOMINATOR);

					scoreContext.pushHistory("Change time signature", prev, scoreContext.score);
				}
				UI::endPropertyColumns();

				// Cannot remove the first time signature
				if (eventEdit.editIndex != 0)
				{
					ImGui::Separator();
					if (ImGui::Button(getString("remove"), ImVec2(-1, UI::btnSmall.y + 2)))
					{
						ImGui::CloseCurrentPopup();
						Score prev = scoreContext.score;
						scoreContext.score.timeSignatures.erase(eventEdit.editIndex);
						scoreContext.pushHistory("Remove time signature", prev, scoreContext.score);
					}
				}
			}
			else if (eventEdit.editEventType == EventType::SpeedChange)
			{
				const auto speed_change = scoreContext.score.speedChanges.find(eventEdit.editIndex);
				if (speed_change == scoreContext.score.speedChanges.end())
				{
					ImGui::CloseCurrentPopup();
					ImGui::EndPopup();
					return;
				}

				UI::beginPropertyColumns("speed_change_speed");
				UI::addFloatProperty(getString("speed_change_speed"), eventEdit.editSpeedChange,
				                     "%.3f");
				SpeedChange& speedChange = scoreContext.score.speedChanges[eventEdit.editIndex];
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					Score prev = scoreContext.score;
					speedChange.speed = eventEdit.editSpeedChange;
					scoreContext.pushHistory("Change speed", prev, scoreContext.score);
				}
				if (UI::addCheckboxProperty(getString("interpolation"), eventEdit.editInterpolation))
				{
					Score prev = scoreContext.score;
					speedChange.interpolation = eventEdit.editInterpolation;
					scoreContext.pushHistory("Change speed change interpolation", prev, scoreContext.score);
				}
				if (UI::addCheckboxProperty(getString("speed_addition"), eventEdit.editSpeedAddition))
				{
					Score prev = scoreContext.score;
					speedChange.speedAddition = eventEdit.editSpeedAddition;
					scoreContext.pushHistory("Change speed addition", prev, scoreContext.score);
				}
				UI::endPropertyColumns();

				ImGui::Separator();
				if (ImGui::Button(getString("remove"), ImVec2(-1, UI::btnSmall.y + 2)))
				{
					ImGui::CloseCurrentPopup();
					Score prev = scoreContext.score;
					scoreContext.score.speedChanges.erase(eventEdit.editIndex);
					scoreContext.pushHistory("Remove speed change", prev, scoreContext.score);
				}
			}
			else if (eventEdit.editEventType == EventType::TimeSkip)
			{
				const auto time_skip = scoreContext.score.timeSkips.find(eventEdit.editIndex);
				if (time_skip == scoreContext.score.timeSkips.end())
				{
					ImGui::CloseCurrentPopup();
					ImGui::EndPopup();
					return;
				}

				UI::beginPropertyColumns("time_skip_value");
				UI::addFloatProperty(getString("time_skip_value"), eventEdit.editTimeSkip, "%.3f");
				TimeSkip& timeSkip = time_skip->second;
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					Score prev = scoreContext.score;
					timeSkip.skip = eventEdit.editTimeSkip;
					scoreContext.pushHistory("Change time skip", prev, scoreContext.score);
				}
				// Sync tool value so newly placed timeskips don't inherit this popup edit
				// (keep edit.timeSkipValue as the tool's own value, reset to default on each popup open)
				// edit.timeSkipValue is intentionally NOT updated from the popup
				UI::endPropertyColumns();

				UI::beginPropertyColumns("time_skip_speed_product");
				if (UI::addCheckboxProperty(getString("speed_product"), timeSkip.speedProduct))
				{
					Score prev = scoreContext.score;
					scoreContext.pushHistory("Change speed product", prev, scoreContext.score);
				}
				UI::endPropertyColumns();

				UI::beginPropertyColumns("time_skip_late");
				if (UI::addCheckboxProperty(getString("late"), timeSkip.late))
				{
					Score prev = scoreContext.score;
					scoreContext.pushHistory("Change time skip late", prev, scoreContext.score);
				}
				UI::endPropertyColumns();

				ImGui::Separator();
				if (ImGui::Button(getString("remove"), ImVec2(-1, UI::btnSmall.y + 2)))
				{
					ImGui::CloseCurrentPopup();
					Score prev = scoreContext.score;
					scoreContext.score.timeSkips.erase(eventEdit.editIndex);
					scoreContext.pushHistory("Remove time skip", prev, scoreContext.score);
				}
			}
			else if (eventEdit.editEventType == EventType::Hider)
			{
				const auto hider_it = scoreContext.score.hiders.find(eventEdit.editIndex);
				if (hider_it == scoreContext.score.hiders.end())
				{
					ImGui::CloseCurrentPopup();
					ImGui::EndPopup();
					return;
				}

				Hider& hider = hider_it->second;
				const int minOpacity = -100;
				UI::beginPropertyColumns("hider_opacity");
				UI::addIntProperty(getString("opacity"), eventEdit.editHiderOpacity, "%d", minOpacity, 100);
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					Score prev = scoreContext.score;
					hider.opacity = std::clamp(eventEdit.editHiderOpacity, minOpacity, 100);
					scoreContext.pushHistory("Change hider opacity", prev, scoreContext.score);
				}
				
				if (UI::addCheckboxProperty(getString("interpolation"), eventEdit.editInterpolation))
				{
					Score prev = scoreContext.score;
					hider.interpolation = eventEdit.editInterpolation;
					scoreContext.pushHistory("Change hider interpolation", prev, scoreContext.score);
				}
				if (UI::addCheckboxProperty(getString("opacity_multiplication"), eventEdit.editOpacityMultiplication))
				{
					Score prev = scoreContext.score;
					hider.opacityMultiplication = eventEdit.editOpacityMultiplication;
					scoreContext.pushHistory("Change hider opacity multiplication", prev, scoreContext.score);
				}
				UI::endPropertyColumns();

				ImGui::Separator();
				if (ImGui::Button(getString("remove"), ImVec2(-1, UI::btnSmall.y + 2)))
				{
					ImGui::CloseCurrentPopup();
					Score prev = scoreContext.score;
					scoreContext.score.hiders.erase(eventEdit.editIndex);
					scoreContext.pushHistory("Remove hider", prev, scoreContext.score);
				}
			}
			else if (eventEdit.editEventType == EventType::Waypoint)
			{
				if (eventEdit.editIndex >= scoreContext.score.waypoints.size())
				{
					ImGui::CloseCurrentPopup();
					ImGui::EndPopup();
					return;
				}

				UI::beginPropertyColumns("waypoint_name");
				UI::addStringProperty(getString("waypoint_name"), eventEdit.editWaypointName);
				Waypoint& waypoint = scoreContext.score.waypoints[eventEdit.editIndex];
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					Score prev = scoreContext.score;
					waypoint.waypoint_name = eventEdit.editWaypointName;

					scoreContext.pushHistory("Change waypoint", prev, scoreContext.score);
				}
				UI::endPropertyColumns();

				ImGui::Separator();
				if (ImGui::Button(getString("remove"), ImVec2(-1, UI::btnSmall.y + 2)))
				{
					ImGui::CloseCurrentPopup();
					Score prev = scoreContext.score;
					scoreContext.score.waypoints.erase(scoreContext.score.waypoints.begin() +
					                                   eventEdit.editIndex);
					scoreContext.scoreStats.calculateStats(scoreContext.score,
					                                       scoreContext.cursorTick);
					scoreContext.pushHistory("Remove waypoint", prev, scoreContext.score);
				}
			}
			ImGui::EndPopup();
		}
	}

	bool ScoreEditorTimeline::eventControl(const float xPos, Vector2 pos, const ImU32 color,
	                                       const char* const txt, const bool enabled)
	{
		const auto drawList = ImGui::GetWindowDrawList();

		if (!drawList)
		{
			return false;
		}

		pos.x = floorf(pos.x);
		pos.y = floorf(pos.y);

		ImGui::PushID(pos.y);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 1, 0 });
		const auto isActivated = UI::coloredButton(
		    txt, { pos.x, pos.y - ImGui::GetFrameHeightWithSpacing() }, { -1, -1 }, color, enabled);

		if (strstr(txt, "BPM") && ImGui::IsItemHovered() &&
		    ImGui::IsMouseReleased(ImGuiMouseButton_Right))
		{
			hasRightClickedBPM = true;

			const auto rightClickedTempo = std::ranges::find(
			    std::as_const(scoreContext.score.tempoChanges), hoverTick, &Tempo::tick);
			if (rightClickedTempo != scoreContext.score.tempoChanges.cend())
			{
				rightClickedTempoTick = rightClickedTempo->tick;
			}
		}

		ImGui::PopStyleVar();
		ImGui::PopID();
		drawList->AddLine({ xPos, pos.y }, { pos.x + ImGui::GetItemRectSize().x, pos.y }, color,
		                  primaryLineThickness);

		return isActivated;
	}

	bool ScoreEditorTimeline::bpmControl(const Score& score, const Tempo& tempo)
	{
		return bpmControl(score, tempo.bpm, tempo.tick, !playing);
	}

	bool ScoreEditorTimeline::bpmControl(const Score& score, const float bpm, const int tick,
	                                     const bool enabled)
	{
		float dpiScale = ImGui::GetMainViewport()->DpiScale;
		Vector2 pos{ getTimelineEndX(score) + (15 * dpiScale),
			         position.y - tickToPosition(tick) + visualOffset };
		return eventControl(getTimelineEndX(score), pos, tempoColor,
		                    IO::formatString("%g BPM", bpm).c_str(), enabled);
	}

	bool ScoreEditorTimeline::timeSignatureControl(const Score& score, const int numerator,
	                                               const int denominator, const int tick,
	                                               const bool enabled)
	{
		float dpiScale = ImGui::GetMainViewport()->DpiScale;
		Vector2 pos{ getTimelineEndX(score) + (78 * dpiScale),
			         position.y - tickToPosition(tick) + visualOffset };
		return eventControl(getTimelineEndX(score), pos, timeColor,
		                    IO::formatString("%d/%d", numerator, denominator).c_str(), enabled);
	}

	bool ScoreEditorTimeline::waypointControl(const Score& score, const Waypoint& waypoint)
	{
		const auto dpiScale = ImGui::GetMainViewport()->DpiScale;
		const auto txtWidth = ImGui::CalcTextSize(waypoint.waypoint_name.c_str()).x;
		const auto btnWidth = std::max(txtWidth + 5.0f, 30.0f) + ImGui::GetStyle().FramePadding.x + 2.0f;
		const auto rightMargin = 15.0f * dpiScale;
		const Vector2 pos{ getTimelineStartX(score) - rightMargin - btnWidth,
			               position.y - tickToPosition(waypoint.tick) + visualOffset };
		return eventControl(getTimelineStartX(score), pos, waypointColor,
		                    waypoint.waypoint_name.c_str(), true);
	}

	void ScoreEditorTimeline::previousTick(ScoreContext& context)
	{
		if (playing || context.cursorTick == 0)
		{
			return;
		}

		context.cursorTick = std::max(
		    roundTickDown(context.cursorTick, division) - ((TICKS_PER_BEAT * 4) / division), 0);
		lastSelectedTick = context.cursorTick;
		focusCursor(context, Direction::Down);
		context.scoreStats.calculateStats(context.score, context.cursorTick);
	}

	void ScoreEditorTimeline::nextTick(ScoreContext& context)
	{
		if (playing)
		{
			return;
		}

		context.cursorTick =
		    roundTickDown(context.cursorTick, division) + ((TICKS_PER_BEAT * 4) / division);
		lastSelectedTick = context.cursorTick;
		focusCursor(context, Direction::Up);
		context.scoreStats.calculateStats(context.score, context.cursorTick);
	}

	TimelineMode ScoreEditorTimeline::getMode() const { return currentMode; }

	void ScoreEditorTimeline::changeMode(const TimelineMode mode)
	{
		currentMode = mode;
		insertingHold = false;
	}

	int ScoreEditorTimeline::roundTickDown(const int tick, const int division)
	{
		int sub = (TICKS_PER_BEAT * 4) / division;
		return sub > 0 ? std::max(tick - (tick % sub), 0) : tick;
	}

	void ScoreEditorTimeline::quantizeSelection()
	{
		bool changed = false;
		Score prev = scoreContext.score;

		const int subdivision = (TICKS_PER_BEAT * 4) / division;
		if (subdivision <= 0)
		{
			return;
		}

		for (const auto id : scoreContext.selectedNotes)
		{
			Note& n = scoreContext.score.notes.at(id);
			int newTick = std::max((int)std::round((float)n.tick / subdivision) * subdivision, 0);
			if (n.tick != newTick)
			{
				n.tick = newTick;
				changed = true;
			}
		}

		for (const auto id : scoreContext.selectedSpeedChanges)
		{
			SpeedChange& sc = scoreContext.score.speedChanges.at(id);
			int newTick = std::max((int)std::round((float)sc.tick / subdivision) * subdivision, 0);
			if (sc.tick != newTick)
			{
				sc.tick = newTick;
				changed = true;
			}
		}

		if (changed)
		{
			scoreContext.pushHistory("Quantize selection", prev, scoreContext.score);
		}
	}

	void ScoreEditorTimeline::insertTap(const EditArgs& edit) const
	{
		Score prev = scoreContext.score;

		Note newNote = inputNotes.tap;
		newNote.ID = nextNoteID++;
		newNote.layer_id = scoreContext.selectedLayer;

		scoreContext.score.notes[newNote.ID] = newNote;

		scoreContext.clearSelection();
		scoreContext.selectedNotes.insert(newNote.ID);

		scoreContext.pushHistory("Insert tap", prev, scoreContext.score);
	}

	void ScoreEditorTimeline::insertHold(const EditArgs& edit) const
	{
		Score prev = scoreContext.score;

		Note holdStart = inputNotes.holdStart;
		Note holdEnd = inputNotes.holdEnd;

		if (holdStart.tick == holdEnd.tick)
		{
			holdEnd.tick += (TICKS_PER_BEAT * 4) / division;
		}
		else if (holdStart.tick > holdEnd.tick)
		{
			std::swap(holdStart, holdEnd);
			if (!holdStart.isFlick())
				holdStart.setType(NoteType::HoldStart);
			if (!holdEnd.isFlick())
				holdEnd.setType(NoteType::HoldEnd);
		}

		holdStart.ID = nextNoteID++;
		holdStart.layer_id = scoreContext.selectedLayer;

		holdEnd.ID = nextNoteID++;
		holdEnd.parentID = holdStart.ID;
		holdEnd.layer_id = scoreContext.selectedLayer;

		scoreContext.score.notes[holdStart.ID] = holdStart;
		scoreContext.score.notes[holdEnd.ID] = holdEnd;
		scoreContext.score.holdNotes[holdStart.ID] = {
			{
			    holdStart.ID,
			    holdStart.getStepType(),
			},
			{},
			{
			    holdEnd.ID,
			    holdEnd.getStepType(),
			},
		};

		scoreContext.clearSelection();
		scoreContext.selectedNotes.insert(holdStart.ID);

		scoreContext.pushHistory("Insert hold", prev, scoreContext.score);
	}

	void ScoreEditorTimeline::insertHoldStep(const EditArgs& edit, const int holdId)
	{
		// make sure the hold data exists
		if (scoreContext.score.holdNotes.find(holdId) == scoreContext.score.holdNotes.end())
		{
			return;
		}

		// make sure the parent hold note exists
		if (scoreContext.score.notes.find(holdId) == scoreContext.score.notes.end())
		{
			return;
		}

		Score prev = scoreContext.score;

		HoldNote& hold = scoreContext.score.holdNotes[holdId];
		Note holdStart = scoreContext.score.notes[holdId];

		Note holdStep = inputNotes.holdStep;
		holdStep.ID = nextNoteID++;
		holdStep.parentID = holdStart.ID;
		holdStep.layer_id = scoreContext.selectedLayer;

		Note& oldEnd = scoreContext.score.notes.at(hold.hold_end.ID);
		if (holdStep.tick > oldEnd.tick)
		{
			if (!oldEnd.isFlick())
			{
				oldEnd.setType(NoteType::HoldMid);
			}
			if (!holdStep.isFlick())
			{
				holdStep.setType(NoteType::HoldEnd);
			}

			hold.steps.push_back({
				oldEnd.ID,
				oldEnd.getStepType()
			});

			if (holdStep.getStepType() == HoldStepType::Skip)
			{
				holdStep.setStepType(HoldStepType::Normal);
			}
			if (!holdStep.isFlick() && holdStep.earlyWindowShortenType == ShortenToWindowType::Good)
			{
				holdStep.earlyWindowShortenType = ShortenToWindowType::None;
			}
			scoreContext.score.notes[holdStep.ID] = holdStep;
			hold.hold_end.ID = holdStep.ID;
			hold.hold_end.step_type = holdStep.getStepType();
		}
		else
		{
			scoreContext.score.notes[holdStep.ID] = holdStep;
			hold.steps.push_back({
				holdStep.ID,
				holdStep.getStepType(),
			});
		}

		// sort steps in-case the step is inserted before/after existing steps
		hold.sortHoldSteps(scoreContext.score);

		scoreContext.clearSelection();
		scoreContext.selectedNotes.insert(holdStep.ID);

		updateHolds();

		scoreContext.pushHistory("Insert hold step", prev, scoreContext.score);
	}

	void ScoreEditorTimeline::insertFlickLeft(const EditArgs& edit) const
	{
		Score prev = scoreContext.score;

		Note newNote = inputNotes.flickLeft;
		newNote.ID = nextNoteID++;
		newNote.layer_id = scoreContext.selectedLayer;
		newNote.flick = FlickType::Left;

		scoreContext.score.notes[newNote.ID] = newNote;

		scoreContext.clearSelection();
		scoreContext.selectedNotes.insert(newNote.ID);

		scoreContext.pushHistory("Insert flick left", prev, scoreContext.score);
	}

	void ScoreEditorTimeline::insertFlickRight(const EditArgs& edit) const
	{
		Score prev = scoreContext.score;

		Note newNote = inputNotes.flickRight;
		newNote.ID = nextNoteID++;
		newNote.layer_id = scoreContext.selectedLayer;
		newNote.flick = FlickType::Right;

		scoreContext.score.notes[newNote.ID] = newNote;

		scoreContext.clearSelection();
		scoreContext.selectedNotes.insert(newNote.ID);

		scoreContext.pushHistory("Insert flick right", prev, scoreContext.score);
	}

	void ScoreEditorTimeline::insertFlickUp(const EditArgs& edit) const
	{
		Score prev = scoreContext.score;

		Note newNote = inputNotes.flickUp;
		newNote.ID = nextNoteID++;
		newNote.layer_id = scoreContext.selectedLayer;
		newNote.flick = FlickType::Up;

		scoreContext.score.notes[newNote.ID] = newNote;

		scoreContext.clearSelection();
		scoreContext.selectedNotes.insert(newNote.ID);

		scoreContext.pushHistory("Insert flick up", prev, scoreContext.score);
	}

	void ScoreEditorTimeline::insertFlickDown(const EditArgs& edit) const
	{
		Score prev = scoreContext.score;

		Note newNote = inputNotes.flickDown;
		newNote.ID = nextNoteID++;
		newNote.layer_id = scoreContext.selectedLayer;
		newNote.flick = FlickType::Down;

		scoreContext.score.notes[newNote.ID] = newNote;

		scoreContext.clearSelection();
		scoreContext.selectedNotes.insert(newNote.ID);

		scoreContext.pushHistory("Insert flick down", prev, scoreContext.score);
	}

	void ScoreEditorTimeline::debug(const ScoreContext& context) const
	{
		ImGui::Text("Window position: (%.2f, %.2f)\nWindow size: (%.2f, %.2f)", position.x,
		            position.y, size.x, size.y);
		ImGui::Separator();

		ImGui::Text("Mouse position: (%.2f, %.2f)\nMouse in timeline: %s", mousePos.x, mousePos.y,
		            boolToString(mouseInTimeline));
		ImGui::Separator();

		ImGui::Text("Minimum offset: %g\nCurrent offset: %g\nMaximum offset: %g", minOffset, offset,
		            maxOffset);
		ImGui::Separator();

		if (mouseInTimeline)
		{
			ImGui::Text("Hover lane: %d\nHover tick: %d", hoverLane, hoverTick);
		}
		else
		{
			ImGui::TextDisabled("Hover lane: --\nHover tick: --");
		}

		ImGui::Text("Last selected tick : %d", lastSelectedTick);
		ImGui::Separator();

		if (ImGui::CollapsingHeader("Hover Note", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Text("Hovering note ID: %d", hoveredNoteID);
			ImGui::Text("Holding note ID: %d", holdingNote);

			auto it = context.score.notes.find(hoveredNoteID);
			if (it != context.score.notes.end())
			{
				const Note& note = it->second;
				ImGui::Text("ID: %d\nType: %d\nTick: %d\nLane: %d\nWidth: %d\nFlick: %s", note.ID,
				            note.getType(), note.tick, note.lane, note.width,
				            flickTypes[static_cast<int>(note.flick)]);
			}
			else
			{
				// Prevent window scrolling from jumping around
				ImGui::TextDisabled("ID: -\nType: -\nTick: -\nLane: -\nWidth: -\nFlick: -");
			}
		}
	}

	void ScoreEditorTimeline::setPlaybackSpeed(const float speed)
	{
		playbackSpeed = std::clamp(speed, MIN_PLAYBACK_SPEED, MAX_PLAYBACK_SPEED);
		scoreContext.audio.setPlaybackSpeed(playbackSpeed, time);

		// HACK: re-sync
		if (playing)
		{
			const auto goBack = config.returnToLastSelectedTickOnPause;
			config.returnToLastSelectedTickOnPause = false;

			setPlaying(scoreContext, false);
			setPlaying(scoreContext, true);

			config.returnToLastSelectedTickOnPause = goBack;
		}
	}

	bool ScoreEditorTimeline::isPlaying() const { return playing; }

	void ScoreEditorTimeline::setPlaying(ScoreContext& context, const bool state)
	{
		if (playing == state)
		{
			return;
		}

		playing = state;
		if (playing)
		{
			playStartTime = time;
			context.audio.seekMusic(time);
			context.audio.playMusic(time);
			context.audio.setLastPlaybackTime(time);
			context.audio.syncAudioEngineTimer();
			engineStartTime = context.audio.getAudioEngineAbsoluteTime();
			firstFrameOfPlayback = true;
		}
		else
		{
			if (config.returnToLastSelectedTickOnPause)
			{
				context.cursorTick = lastSelectedTick;
				offset = std::max(minOffset, tickToPosition(context.cursorTick) +
				                                 (size.y * (1.f - config.cursorPositionThreshold)));
				context.scoreStats.calculateStats(context.score, context.cursorTick);
			}

			context.audio.stopSoundEffects(false);
			context.audio.stopMusic();
		}
	}

	void ScoreEditorTimeline::stopPlaying(ScoreContext& context)
	{
		playing = false;
		time = lastSelectedTick = context.cursorTick = 0;
		offset = std::max(minOffset, tickToPosition(context.cursorTick) +
		                                 (size.y * (1.f - config.cursorPositionThreshold)));

		context.audio.stopSoundEffects(false);
		context.audio.stopMusic();
		context.scoreStats.calculateStats(context.score, context.cursorTick);
	}

	void ScoreEditorTimeline::seekToTime(ScoreContext& context, float sec)
	{
		sec = std::max(0.0f, sec);
		time = sec;
		int targetTick = std::max(0, accumulateTicks(sec, TICKS_PER_BEAT, context.score.tempoChanges));
		lastSelectedTick = context.cursorTick = targetTick;
		offset = std::max(minOffset, tickToPosition(context.cursorTick) +
		                                 (size.y * (1.f - config.cursorPositionThreshold)));
		context.scoreStats.calculateStats(context.score, context.cursorTick);

		if (playing)
		{
			playStartTime = time;
			context.audio.stopSoundEffects(false);
			context.audio.seekMusic(time);
			context.audio.playMusic(time);
			context.audio.setLastPlaybackTime(time);
			context.audio.syncAudioEngineTimer();
			engineStartTime = context.audio.getAudioEngineAbsoluteTime();
			playingNoteSounds.clear();
		}
	}

	void ScoreEditorTimeline::updateNoteSE()
	{
		if (!playing)
		{
			return;
		}

		static auto singleNoteSEFunc = [this](const Note& note, const float notePlayTime)
		{
			std::string_view se = note.getSE(scoreContext.score);
			std::string key = std::to_string(note.tick) + "-" + se.data();
			if (!se.empty() && (playingNoteSounds.find(key) == playingNoteSounds.end()))
			{
				scoreContext.audio.playSoundEffect(se.data(), notePlayTime, -1, time);
				playingNoteSounds.insert(key);
			}
		};

		auto getNextActiveNoteInHold = [this](const Note& note) -> const Note*
		{
			bool isStart = note.isHoldStart(scoreContext.score.holdNotes);
			int parentID = isStart ? note.ID : note.parentID;
			if (parentID == -1 || scoreContext.score.holdNotes.find(parentID) == scoreContext.score.holdNotes.end())
				return nullptr;

			const auto& hn = scoreContext.score.holdNotes.at(parentID);
			
			if (isStart)
			{
				for (const auto& step : hn.steps)
				{
					if (step.step_type != HoldStepType::Skip && scoreContext.score.notes.find(step.ID) != scoreContext.score.notes.end())
						return &scoreContext.score.notes.at(step.ID);
				}
				if (scoreContext.score.notes.find(hn.hold_end.ID) != scoreContext.score.notes.end())
					return &scoreContext.score.notes.at(hn.hold_end.ID);
			}
			else if (note.isHoldMid(scoreContext.score.holdNotes))
			{
				if (note.getStepType() == HoldStepType::Skip)
					return nullptr;

				bool foundCurrent = false;
				for (const auto& step : hn.steps)
				{
					if (foundCurrent)
					{
						if (step.step_type != HoldStepType::Skip && scoreContext.score.notes.find(step.ID) != scoreContext.score.notes.end())
							return &scoreContext.score.notes.at(step.ID);
					}
					else if (step.ID == note.ID)
					{
						foundCurrent = true;
					}
				}
				if (foundCurrent && scoreContext.score.notes.find(hn.hold_end.ID) != scoreContext.score.notes.end())
					return &scoreContext.score.notes.at(hn.hold_end.ID);
			}
			return nullptr;
		};

		auto playHoldSegmentSE = [this](const Note& n1, const Note& n2, float n1PlayTime)
		{
			float n2Time =
			    accumulateDuration(n2.tick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
			float n2PlayTime = n2Time - playStartTime;
			float adjustedEndTime = n2PlayTime;

			const char* connectSE = n2.connectorSfx == CustomSoundEffect::Alt2   ? SE_CONNECT2
			                        : n2.connectorSfx == CustomSoundEffect::Alt3 ? SE_CONNECT3
			                        : n2.connectorSfx == CustomSoundEffect::Alt4 ? SE_CONNECT4
			                        : n2.connectorSfx == CustomSoundEffect::Mute ? SE_NONE
			                                                                     : SE_CONNECT;

			if (connectSE[0] != '\0')
			{
				scoreContext.audio.playSoundEffect(connectSE, n1PlayTime, adjustedEndTime, time);
			}
		};

		playingNoteSounds.clear();
		for (const auto& [id, note] : scoreContext.score.notes)
		{
			float noteTime =
			    accumulateDuration(note.tick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
			float notePlayTime = noteTime - playStartTime;
			float offsetNoteTime = noteTime - (AUDIO_LOOK_AHEAD * playbackSpeed);

			if (offsetNoteTime >= timeLastFrame && offsetNoteTime < time)
			{
				singleNoteSEFunc(note, notePlayTime);
				const Note* nextNote = getNextActiveNoteInHold(note);
				if (nextNote)
				{
					playHoldSegmentSE(note, *nextNote, notePlayTime);
				}
			}
			else if (firstFrameOfPlayback)
			{
				if (noteTime >= time && offsetNoteTime < time)
				{
					singleNoteSEFunc(note, notePlayTime);
				}

				const Note* nextNote = getNextActiveNoteInHold(note);
				if (nextNote)
				{
					float nextNoteTime = accumulateDuration(nextNote->tick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
					if ((noteTime - time) <= AUDIO_LOOK_AHEAD && nextNoteTime > time)
					{
						playHoldSegmentSE(note, *nextNote, std::max(0.0f, notePlayTime));
					}
				}
			}
		}
	}

	void ScoreEditorTimeline::updateMetronomeSE()
	{
		if (!playing || !config.metronome || config.metronomeVolume <= 0.0f)
		{
			firstFrameOfPlayback = false;
			return;
		}

		float fromTime = timeLastFrame + (AUDIO_LOOK_AHEAD * playbackSpeed);
		float toTime = time + (AUDIO_LOOK_AHEAD * playbackSpeed);

		if (firstFrameOfPlayback)
		{
			fromTime = time;
			toTime = time + (AUDIO_LOOK_AHEAD * playbackSpeed);
		}

		if (toTime <= fromTime)
		{
			firstFrameOfPlayback = false;
			return;
		}

		int startTick = std::max(0, accumulateTicks(fromTime, TICKS_PER_BEAT, scoreContext.score.tempoChanges));
		int endTick = std::max(0, accumulateTicks(toTime, TICKS_PER_BEAT, scoreContext.score.tempoChanges));

		int startMeasure = accumulateMeasures(startTick, TICKS_PER_BEAT, scoreContext.score.timeSignatures);
		int endMeasure = accumulateMeasures(endTick, TICKS_PER_BEAT, scoreContext.score.timeSignatures);

		for (int m = startMeasure; m <= endMeasure; ++m)
		{
			int tsIndex = findTimeSignature(m, scoreContext.score.timeSignatures);
			const auto& ts = scoreContext.score.timeSignatures[tsIndex];
			int measureStartTick = measureToTicks(m, TICKS_PER_BEAT, scoreContext.score.timeSignatures);
			int ticksPerMeasure = static_cast<int>(beatsPerMeasure(ts) * TICKS_PER_BEAT);
			int beatTicks = ticksPerMeasure / ts.numerator;

			for (int b = 0; b < ts.numerator; ++b)
			{
				int beatTick = measureStartTick + (b * beatTicks);
				float beatTime = accumulateDuration(beatTick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
				float offsetBeatTime = beatTime - (AUDIO_LOOK_AHEAD * playbackSpeed);

				bool shouldPlay = false;
				if (offsetBeatTime >= timeLastFrame && offsetBeatTime < time)
				{
					shouldPlay = true;
				}
				else if (firstFrameOfPlayback && beatTime >= time && offsetBeatTime < time)
				{
					shouldPlay = true;
				}

				if (shouldPlay)
				{
					float beatPlayTime = beatTime - playStartTime;
					const char* se = (b == 0) ? SE_METRONOME_STRONG : SE_METRONOME_WEAK;
					scoreContext.audio.playSoundEffect(se, beatPlayTime, -1, time);
				}
			}
		}
		firstFrameOfPlayback = false;
	}

	void ScoreEditorTimeline::drawWaveform() const
	{
		const auto drawList = ImGui::GetWindowDrawList();

		if (!drawList)
		{
			return;
		}

		const ImU32 waveformColorL = Color::abgrToInt(
		    std::clamp((int)(config.waveformOpacity * 255), 0, 255), config.waveformColor.b * 255,
		    config.waveformColor.g * 255, config.waveformColor.r * 255);
		const ImU32 waveformColorR = Color::abgrToInt(
		    std::clamp((int)(config.waveformOpacity * 255), 0, 255), config.waveformColor.b * 255,
		    config.waveformColor.g * 255, config.waveformColor.r * 255);

		// Ideally this should be calculated based on the current BPM
		const double secondsPerPixel = WAVEFORM_SECONDS_PER_PIXEL / zoom;
		const auto durationSeconds = scoreContext.waveformL.durationInSeconds;
		const double musicOffsetInSeconds = scoreContext.workingData.musicOffset / 1'000.f;

		const auto timelineMidPosition = std::midpoint(getTimelineStartX(), getTimelineEndX());

		for (uint8_t index = 0; index < 2; index++)
		{
			const bool rightChannel = index == 1;
			const auto& waveform = rightChannel ? scoreContext.waveformR : scoreContext.waveformL;
			if (waveform.isEmpty())
			{
				continue;
			}

			const ImU32 waveformColor = rightChannel ? waveformColorR : waveformColorL;
			const auto& mip = waveform.findClosestMip(secondsPerPixel);

			for (int y = visualOffset - size.y; y < visualOffset; y += 1)
			{
				const int tick = positionToTick(y);

				// Small accuracy loss by converting to ticks but shouldn't be too noticeable
				const double secondsAtPixel =
				    accumulateDuration(tick, TICKS_PER_BEAT, scoreContext.score.tempoChanges) -
				    musicOffsetInSeconds;
				const bool outOfBounds =
				    secondsAtPixel < 0 || secondsAtPixel > waveform.durationInSeconds;

				auto amplitude =
				    std::max(waveform.getAmplitudeAt(mip, secondsAtPixel, secondsPerPixel), 0.0f);
				auto barValue = outOfBounds ? 0.0f : (amplitude * std::min(laneWidth * 6, 180.0f));
				auto rectYPosition = floorf(position.y + visualOffset - y);
				// WARNING: A thickness of 0.5 or less does not draw with integrated graphics
				// (optimization? limitation?)

				const auto timelineMidPosition =
				    std::midpoint(getTimelineStartX(), getTimelineEndX());
				const ImVec2 rect1(timelineMidPosition, rectYPosition);
				const ImVec2 rect2(timelineMidPosition +
				                       (std::max(0.75f, barValue) * (rightChannel ? 1 : -1)),
				                   rectYPosition + 0.75f);
				drawList->AddRectFilled(rect1, rect2, waveformColor);
			}
		}
	}

	void ScoreEditorTimeline::scrollTimeline(ScoreContext& context, const int tick)
	{
		context.cursorTick = tick;
		offset = std::max(minOffset, tickToPosition(context.cursorTick) +
		                                 (size.y * (1.f - config.cursorPositionThreshold)));
		context.scoreStats.calculateStats(context.score, context.cursorTick);
	}

	ScoreEditorTimeline::NoteTransform
	ScoreEditorTimeline::NoteTransform::fromNote(const Note& note)
	{
		return NoteTransform{ note.tick, note.lane, note.width };
	}

	bool ScoreEditorTimeline::NoteTransform::isSame(const Note& note) const
	{
		return tick == note.tick && lane == note.lane && width == note.width;
	}

	void ScoreEditorTimeline::drawHiderNote(const Hider& hider, const Color& tint,
	                                           const int offsetTick, const int offsetLane,
	                                           const bool isOnSelectedLayer, bool isPreview) const
	{
		Vector2 notePosition{ laneToPosition(hider.lane + offsetLane),
			                  getNoteYPosFromTick(hider.tick + offsetTick) };
		if (notePosition.y < 0.f || notePosition.y > size.y + position.y + 100.f)
			return;

		const int baseZ = isPreview ? 90 : (isOnSelectedLayer ? 70 : 30);
		const auto z = baseZ + (int)ZIndex::Note;

		const char* texName = getHiderTextureName(hider);

		float actualWidth = laneToPosition(hider.lane + hider.width) - laneToPosition(hider.lane);
		float drawX = notePosition.x;

		float spriteSize = laneWidth * 1.75f;
		scoreRenderer->drawSprite(
		    { drawX + actualWidth * 0.5f - spriteSize * 0.5f, notePosition.y },
		    { spriteSize, spriteSize }, texName, tint, z);

		if (hider.sublayer_id)
		{
			scoreRenderer->drawSprite(
			    { drawX + actualWidth - laneWidth / 6.0f, notePosition.y - laneWidth / 2 },
			    { laneWidth / 3.0f, laneWidth / 2.5f }, "note_grouped_marker", tint, z);
		}

		if (hider.opacityMultiplication)
		{
			float badgeSize = laneWidth * 0.33f;
			float badgeX = drawX + actualWidth * 0.5f + laneWidth * 0.40f;
			float badgeY = notePosition.y - laneWidth * 0.12f;
			scoreRenderer->drawSprite(
			    { badgeX, badgeY },
			    { badgeSize, badgeSize }, "timeline_opacity_multiplication", tint, z + 1);
		}

		if (hider.marker > 0)
		{
			const char* markerTex = hider.marker == 1   ? "timeline_mistake_comment"
			                        : hider.marker == 2 ? "timeline_question_comment"
			                                               : "timeline_info_comment";

			float markerSize = laneWidth * 0.35f;
			float markerX = drawX + actualWidth * 0.5f - spriteSize * 0.5f + laneWidth * 0.1f;
			float markerY = notePosition.y + spriteSize * 0.5f - laneWidth * 0.1f;
			scoreRenderer->drawSprite({ markerX, markerY }, { markerSize, markerSize },
			                          markerTex, tint, z + 1);
		}

		bool isMultiplicativeOutsideSublayer = (hider.opacityMultiplication && hider.sublayer_id == 0);
		bool isOverlapping = false;
		if (config.drawNoteOverlapWarnGlow && hider.ID >= 0 && !scoreContext.pasteData.pasting && !isPreview)
		{
			const auto overlappingNote = std::ranges::find_if(
			    scoreContext.score.notes,
			    [&hider](const auto& otherNote)
			    {
				    const auto otherNoteHoldType = otherNote.second.getStepType();
				    const auto otherNoteLane = otherNoteHoldType == HoldStepType::Skip ? otherNote.second.skip_lane : otherNote.second.lane;
				    return otherNote.second.tick == hider.tick && otherNoteLane == hider.lane && otherNoteHoldType != HoldStepType::Hidden;
			    });
			const auto overlappingSpeedChange = std::ranges::find_if(
			    scoreContext.score.speedChanges,
			    [&hider](const auto& otherSpeedChange)
			    {
				    const auto& other = otherSpeedChange.second;
				    return other.tick == hider.tick && other.lane == hider.lane;
			    });
			const auto overlappingTimeSkip = std::ranges::find_if(
			    scoreContext.score.timeSkips,
			    [&hider](const auto& otherTimeSkip)
			    {
				    const auto& other = otherTimeSkip.second;
				    return other.tick == hider.tick && other.lane == hider.lane;
			    });
			const auto overlappingHider = std::ranges::find_if(
			    scoreContext.score.hiders,
			    [&hider](const auto& otherHider)
			    {
				    const auto& other = otherHider.second;
				    return other.ID != hider.ID && other.tick == hider.tick && other.lane == hider.lane;
			    });
			isOverlapping = (overlappingNote != scoreContext.score.notes.cend() ||
			                 overlappingSpeedChange != scoreContext.score.speedChanges.cend() ||
			                 overlappingTimeSkip != scoreContext.score.timeSkips.cend() ||
			                 overlappingHider != scoreContext.score.hiders.cend());
		}

		if ((isMultiplicativeOutsideSublayer || isOverlapping) && hider.ID >= 0 && !scoreContext.pasteData.pasting && !isPreview)
		{
			int roundedLane = std::round(hider.lane);
			if (drawnOverlapPositions.find({hider.tick, roundedLane}) == drawnOverlapPositions.end())
			{
				drawnOverlapPositions.insert({hider.tick, roundedLane});
				scoreRenderer->drawSprite(
				    { drawX + actualWidth * 0.5f - laneWidth * 1.75f, notePosition.y },
				    { laneWidth * 3.5f, laneWidth * 3.5f }, "note_overlap_warn", tint, z - 1);
			}
		}
	}

	void ScoreEditorTimeline::drawHiderText(const Hider& hider, const Color& tint,
	                                           const int offsetTick, const int offsetLane,
	                                           const bool isOnSelectedLayer, bool isPreview) const
	{
		float yPos = getNoteYPosFromTick(hider.tick + offsetTick);
		if (yPos < position.y || yPos > position.y + size.y)
			return;

		Vector2 notePosition{ laneToPosition(hider.lane + offsetLane),
			                  yPos };

		float actualWidth = laneToPosition(hider.lane + hider.width) - laneToPosition(hider.lane);
		float drawX = laneToPosition(hider.lane + offsetLane);

		std::string str = std::to_string(std::abs(hider.opacity));

		ImFont* font = ImGui::GetFont();
		float largeSize = laneWidth * 0.55f;

		ImVec2 textSize = font->CalcTextSizeA(largeSize, FLT_MAX, 0.0f, str.c_str());

		float centerScreenX = position.x + drawX + actualWidth * 0.5f;
		float centerScreenY = position.y - tickToPosition(hider.tick + offsetTick) + visualOffset;

		float startX = centerScreenX - textSize.x * 0.5f;
		float intY = centerScreenY - textSize.y * 0.5f;

		ImU32 textColor = (hider.opacity < 0)
		                      ? ImGui::ColorConvertFloat4ToU32(ImVec4(0.05f, 0.05f, 0.05f, 1.0f))
		                      : ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f));

		ImU32 outlineColor = (hider.opacity < 0)
		                         ? ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 0.9f))
		                         : ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, 0.9f));

		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddText(font, largeSize, { startX - 1.0f, intY }, outlineColor, str.c_str());
		drawList->AddText(font, largeSize, { startX + 1.0f, intY }, outlineColor, str.c_str());
		drawList->AddText(font, largeSize, { startX, intY - 1.0f }, outlineColor, str.c_str());
		drawList->AddText(font, largeSize, { startX, intY + 1.0f }, outlineColor, str.c_str());
		drawList->AddText(font, largeSize, { startX, intY }, textColor, str.c_str());
	}

	bool ScoreEditorTimeline::hiderNoteControl(const Hider& hider, const ImVec2& pos,
	                                              const ImVec2& noteSz, const char* id,
	                                              ImGuiMouseCursor cursor, EditArgs& edit)
	{
		if (!mouseInTimeline && !isHoldingNote)
		{
			return false;
		}

		if (playing)
		{
			return false;
		}

		ImGui::SetCursorScreenPos(pos);
		ImGui::InvisibleButton(id, noteSz);

		if (ImGui::IsItemHovered() && !dragging)
		{
			ImGui::SetMouseCursor(cursor);
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				eventEdit.editIndex = hider.ID;
				eventEdit.editHiderOpacity = hider.opacity;
				eventEdit.editInterpolation = hider.interpolation;
				eventEdit.editIsConnectorHider = hider.isConnector;
				eventEdit.editOpacityMultiplication = hider.opacityMultiplication;
				eventEdit.editEventType = EventType::Hider;
				isHoldingNote = false;
				isMovingNote = false;
				holdingNote = 0;
				ImGui::ClearActiveID();
				ImGui::PopID();
				ImGui::OpenPopup("edit_event");
				ImGui::PushID(IO::formatString("h_%d", hider.ID).c_str());
				return false;
			}
		}

		if (ImGui::IsItemDeactivated())
		{
			const auto& io = ImGui::GetIO();
			bool noChange = false;
			const auto it = scoreContext.score.hiders.find(hider.ID);
			if (it != scoreContext.score.hiders.end())
			{
				noChange = noteTransformOrigin.tick == it->second.tick &&
				           noteTransformOrigin.lane == it->second.lane &&
				           noteTransformOrigin.width == it->second.width;
			}

			if (noChange && !isMovingNote && !io.KeyCtrl && !io.KeyAlt)
			{
				scoreContext.selectedNotes.clear();
				scoreContext.selectedSpeedChanges.clear();
				scoreContext.selectedTimeSkips.clear();
				scoreContext.selectedHiders.clear();
				
				scoreContext.selectedHiders.insert(hider.ID);
			}

			isHoldingNote = false;
			holdingNote = 0;

			if (!noChange && !UI::isAnyPopupOpen())
			{
				scoreContext.pushHistory("Moved hider", prevUpdateScore, scoreContext.score);
			}
		}

		if (ImGui::IsItemActive() && !UI::isAnyPopupOpen())
		{
			ImGui::SetMouseCursor(cursor);
			isHoldingNote = true;

			const auto& io = ImGui::GetIO();
			int opDiff = 0;
			if (ImGui::IsKeyPressed(ImGuiKey_W, true)) opDiff = 10;
			else if (ImGui::IsKeyPressed(ImGuiKey_S, true)) opDiff = -10;
			else if (ImGui::IsKeyPressed(ImGuiKey_D, true)) opDiff = 1;
			else if (ImGui::IsKeyPressed(ImGuiKey_A, true)) opDiff = -1;
			else if (io.MouseWheel != 0 && io.KeyShift) opDiff = io.MouseWheel > 0 ? 1 : -1;

			if (opDiff != 0)
			{
				Score prev = scoreContext.score;
				bool edited = false;

				if (scoreContext.selectedHiders.find(hider.ID) != scoreContext.selectedHiders.end())
				{
					for (int hID : scoreContext.selectedHiders)
					{
						const auto it = scoreContext.score.hiders.find(hID);
						if (it != scoreContext.score.hiders.end())
						{
							const int minOp = -100;
							it->second.opacity = std::clamp(it->second.opacity + opDiff, minOp, 100);
							edited = true;
						}
					}
				}
				else
				{
					const auto it = scoreContext.score.hiders.find(hider.ID);
					if (it != scoreContext.score.hiders.end())
					{
						const int minOp = -100;
						it->second.opacity = std::clamp(it->second.opacity + opDiff, minOp, 100);
						edited = true;
					}
				}

				if (edited)
				{
					scoreContext.pushHistory("Change hider opacity", prev, scoreContext.score);
				}
			}

			if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			{
				if (!isMovingNote)
				{
					prevUpdateScore = scoreContext.score;
					dragStart = mousePos;
					isMovingNote = true;
				}
				return true;
			}
		}

		return false;
	}

	void ScoreEditorTimeline::updateHider(Hider& hider, EditArgs& edit)
	{
		if (!(scoreContext.showAllLayers || scoreContext.selectedLayer == hider.layer_id))
			return;

		const float minLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
		const float maxLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

		const float spriteSize = laneWidth * 1.75f;
		const float hitboxHeight = notesHeight;
		const float btnPosY =
		    position.y - tickToPosition(hider.tick) + visualOffset - (hitboxHeight * 0.5f);
		float btnPosX = laneToPosition(hider.lane) + position.x - 2.0f;
		float hitboxWidth = laneToPosition(hider.lane + hider.width) -
		                    laneToPosition(hider.lane) + 4.0f;

		const ImVec2 pos{ btnPosX, btnPosY };
		const ImVec2 noteSz{ hitboxWidth, hitboxHeight };

		const auto& io = ImGui::GetIO();
		if (ImGui::IsMouseHoveringRect(pos, pos + noteSz, false) && mouseInTimeline)
		{
			isHoveringNote = true;

			const auto noteYDistance =
			    std::abs((btnPosY + notesHeight / 2 - visualOffset - position.y) - mousePos.y);
			if (noteYDistance < minNoteYDistance || io.KeyCtrl)
			{
				minNoteYDistance = noteYDistance;
				hoveredNoteID = -hider.ID - 20000;

				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !UI::isAnyPopupOpen())
				{
					if (!io.KeyCtrl && !io.KeyAlt && scoreContext.selectedHiders.find(hider.ID) == scoreContext.selectedHiders.end())
					{
						scoreContext.selectedNotes.clear();
						scoreContext.selectedSpeedChanges.clear();
						scoreContext.selectedTimeSkips.clear();
						scoreContext.selectedHiders.clear();
					}

					if (io.KeyCtrl)
					{
						if (scoreContext.selectedHiders.find(hider.ID) !=
							scoreContext.selectedHiders.end())
						{
							scoreContext.selectedHiders.erase(hider.ID);
						}
						else
						{
							scoreContext.selectedHiders.insert(hider.ID);
						}
					}
					else
					{
						scoreContext.selectedHiders.insert(hider.ID);
					}

					if (scoreContext.selectedHiders.find(hider.ID) !=
						scoreContext.selectedHiders.end())
					{
						holdingNote = hider.ID;
						Note TransformProxy;
						TransformProxy.tick = hider.tick;
						TransformProxy.lane = hider.lane;
						TransformProxy.width = hider.width;
						noteTransformOrigin = NoteTransform::fromNote(TransformProxy);
					}
				}
			}
		}

		ImGui::PushID(IO::formatString("h_%d", hider.ID).c_str());
		if (hiderNoteControl(hider, pos, noteSz, "hider_btn",
		                        ImGuiMouseCursor_Hand, edit))
		{
			if (isMovingNote)
			{

				const float laneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
				const float snappedLaneOffset = std::round(laneOffset);
				const int tickDiff = snapTickFromPos(-mousePos.y) - snapTickFromPos(-dragStart.y);
				const float minModifierLane = MIN_LANE - 2 - scoreContext.score.metadata.laneExtension;
				const float maxModifierLane = MAX_LANE + 2 + scoreContext.score.metadata.laneExtension;

				float minLaneOffset = -9999.0f;
				float maxLaneOffset = 9999.0f;
				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					float minL = minLane - n.lane;
					float maxL = (maxLane - n.width + 1) - n.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					float minL = minModifierLane - sc.lane;
					float maxL = (maxModifierLane - sc.width + 1) - sc.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					float minL = minModifierLane - ts.lane;
					float maxL = (maxModifierLane - ts.width + 1) - ts.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					float minL = minModifierLane - h.lane;
					float maxL = (maxModifierLane - h.width + 1) - h.lane;
					minLaneOffset = std::max(minLaneOffset, minL);
					maxLaneOffset = std::min(maxLaneOffset, maxL);
				}

				int minTickDiff = -999999;
				bool hasLayerStart = false;
				for (const auto id : scoreContext.selectedNotes)
				{
					const auto it = prevUpdateScore.notes.find(id);
					if (it == prevUpdateScore.notes.end())
						continue;
					const auto& n = it->second;
					minTickDiff = std::max(minTickDiff, -n.tick);
				}
				for (const auto id : scoreContext.selectedSpeedChanges)
				{
					const auto it = prevUpdateScore.speedChanges.find(id);
					if (it == prevUpdateScore.speedChanges.end())
						continue;
					const auto& sc = it->second;
					minTickDiff = std::max(minTickDiff, -sc.tick);
				}
				for (const auto id : scoreContext.selectedTimeSkips)
				{
					const auto it = prevUpdateScore.timeSkips.find(id);
					if (it == prevUpdateScore.timeSkips.end())
						continue;
					const auto& ts = it->second;
					minTickDiff = std::max(minTickDiff, -ts.tick);
				}
				for (const auto id : scoreContext.selectedHiders)
				{
					const auto it = prevUpdateScore.hiders.find(id);
					if (it == prevUpdateScore.hiders.end())
						continue;
					const auto& h = it->second;
					minTickDiff = std::max(minTickDiff, -h.tick);
				}

				const float effectiveLaneOffset = std::clamp(snappedLaneOffset, minLaneOffset, maxLaneOffset);
				const int effectiveTickDiff = hasLayerStart ? 0 : std::max(tickDiff, minTickDiff);

				if (true)
				{
					switch (snapMode)
					{
					case SnapMode::Relative:
					{
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							sc.lane = std::clamp(prevSC.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(prevSC.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							n.lane = std::clamp(prevN.lane + effectiveLaneOffset, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(prevN.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							ts.lane = std::clamp(prevTS.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(prevTS.tick + effectiveTickDiff, 0);
						}
						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							h.lane = std::clamp(prevH.lane + effectiveLaneOffset, minModifierLane,
							                     maxModifierLane - h.width + 1);
							h.tick = std::max(prevH.tick + effectiveTickDiff, 0);
						}
						break;
					}
					case SnapMode::Absolute:
					{
						const auto prevTSIt = prevUpdateScore.hiders.find(hider.ID);
						if (prevTSIt != prevUpdateScore.hiders.end())
						{
							const auto grabbingTick = prevTSIt->second.tick;
							const auto grabbingTickSnapped =
							    roundTickDown(grabbingTick + effectiveTickDiff, division);
							const auto actualDiff = effectiveTickDiff == 0 ? 0 : (grabbingTickSnapped - grabbingTick);

							const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
							const float grabbingPrevLane = prevTSIt->second.lane;
							const float grabbingTargetLane = std::round(grabbingPrevLane + rawLaneOffset);
							const float actualLaneShift = std::clamp(grabbingTargetLane - grabbingPrevLane, minLaneOffset, maxLaneOffset);

							for (const auto id : scoreContext.selectedSpeedChanges)
							{
								const auto curIt = scoreContext.score.speedChanges.find(id);
								const auto prevIt = prevUpdateScore.speedChanges.find(id);
								if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
									continue;
								SpeedChange& sc = curIt->second;
								const SpeedChange& prevSC = prevIt->second;
								sc.lane = std::clamp(prevSC.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - sc.width + 1);
								sc.tick = std::max(prevSC.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedNotes)
							{
								const auto curIt = scoreContext.score.notes.find(id);
								const auto prevIt = prevUpdateScore.notes.find(id);
								if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
									continue;
								Note& n = curIt->second;
								const Note& prevN = prevIt->second;
								n.lane = std::clamp(prevN.lane + actualLaneShift, minLane,
								                    maxLane - n.width + 1);
								n.tick = std::max(prevN.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedTimeSkips)
							{
								const auto curIt = scoreContext.score.timeSkips.find(id);
								const auto prevIt = prevUpdateScore.timeSkips.find(id);
								if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
									continue;
								TimeSkip& ts = curIt->second;
								const TimeSkip& prevTS = prevIt->second;
								ts.lane = std::clamp(prevTS.lane + actualLaneShift, minModifierLane,
								                     maxModifierLane - ts.width + 1);
								ts.tick = std::max(prevTS.tick + actualDiff, 0);
							}
							for (const auto id : scoreContext.selectedHiders)
							{
								const auto curIt = scoreContext.score.hiders.find(id);
								const auto prevIt = prevUpdateScore.hiders.find(id);
								if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
									continue;
								Hider& h = curIt->second;
								const Hider& prevH = prevIt->second;
								h.lane = std::clamp(prevH.lane + actualLaneShift, minModifierLane,
								                    maxModifierLane - h.width + 1);
								h.tick = std::max(prevH.tick + actualDiff, 0);
							}
						}
						break;
					}
					case SnapMode::IndividualAbsolute:
					{
						const float rawLaneOffset = positionToLane(mousePos.x) - positionToLane(dragStart.x);
						for (const auto id : scoreContext.selectedNotes)
						{
							const auto curIt = scoreContext.score.notes.find(id);
							const auto prevIt = prevUpdateScore.notes.find(id);
							if (curIt == scoreContext.score.notes.end() || prevIt == prevUpdateScore.notes.end())
								continue;
							Note& n = curIt->second;
							const Note& prevN = prevIt->second;
							const auto shiftedTick = prevN.tick + effectiveTickDiff;
							const float targetLane = std::round(prevN.lane + rawLaneOffset);
							n.lane = std::clamp(targetLane, minLane,
							                    maxLane - n.width + 1);
							n.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						for (const auto id : scoreContext.selectedSpeedChanges)
						{
							const auto curIt = scoreContext.score.speedChanges.find(id);
							const auto prevIt = prevUpdateScore.speedChanges.find(id);
							if (curIt == scoreContext.score.speedChanges.end() || prevIt == prevUpdateScore.speedChanges.end())
								continue;
							SpeedChange& sc = curIt->second;
							const SpeedChange& prevSC = prevIt->second;
							const auto shiftedTick = prevSC.tick + effectiveTickDiff;
							const float targetLane = std::round(prevSC.lane + rawLaneOffset);
							sc.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - sc.width + 1);
							sc.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						for (const auto id : scoreContext.selectedTimeSkips)
						{
							const auto curIt = scoreContext.score.timeSkips.find(id);
							const auto prevIt = prevUpdateScore.timeSkips.find(id);
							if (curIt == scoreContext.score.timeSkips.end() || prevIt == prevUpdateScore.timeSkips.end())
								continue;
							TimeSkip& ts = curIt->second;
							const TimeSkip& prevTS = prevIt->second;
							const auto shiftedTick = prevTS.tick + effectiveTickDiff;
							const float targetLane = std::round(prevTS.lane + rawLaneOffset);
							ts.lane = std::clamp(targetLane, minModifierLane,
							                     maxModifierLane - ts.width + 1);
							ts.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						for (const auto id : scoreContext.selectedHiders)
						{
							const auto curIt = scoreContext.score.hiders.find(id);
							const auto prevIt = prevUpdateScore.hiders.find(id);
							if (curIt == scoreContext.score.hiders.end() || prevIt == prevUpdateScore.hiders.end())
								continue;
							Hider& h = curIt->second;
							const Hider& prevH = prevIt->second;
							const auto shiftedTick = prevH.tick + effectiveTickDiff;
							const float targetLane = std::round(prevH.lane + rawLaneOffset);
							h.lane = std::clamp(targetLane, minModifierLane,
							                    maxModifierLane - h.width + 1);
							h.tick = std::max(roundTickDown(shiftedTick, division), 0);
						}
						break;
					}
					default:
						break;
					}
				}
			}
		}

		if (ImGui::IsItemDeactivated())
		{
			isMovingNote = false;
		}
		ImGui::PopID();
	}

	void ScoreEditorTimeline::drawDragBoundIndicators()
	{
		const bool pasting = scoreContext.pasteData.pasting;
		if (!isMovingNote && !pasting)
			return;

		struct DragItem
		{
			bool isNote;
			float lane;
			float width;
			int tick;
			float y;
		};

		std::vector<DragItem> items;

		if (isMovingNote)
		{
			for (int id : scoreContext.selectedNotes)
			{
				if (auto it = scoreContext.score.notes.find(id); it != scoreContext.score.notes.end())
				{
					const auto& n = it->second;
					items.push_back({ true, n.lane, n.width, n.tick, getNoteYPosFromTick(n.tick) });
				}
			}
			for (int id : scoreContext.selectedSpeedChanges)
			{
				if (auto it = scoreContext.score.speedChanges.find(id); it != scoreContext.score.speedChanges.end())
				{
					const auto& sc = it->second;
					items.push_back({ false, sc.lane, sc.width, sc.tick, getNoteYPosFromTick(sc.tick) });
				}
			}
			for (int id : scoreContext.selectedTimeSkips)
			{
				if (auto it = scoreContext.score.timeSkips.find(id); it != scoreContext.score.timeSkips.end())
				{
					const auto& ts = it->second;
					items.push_back({ false, ts.lane, ts.width, ts.tick, getNoteYPosFromTick(ts.tick) });
				}
			}
			for (int id : scoreContext.selectedHiders)
			{
				if (auto it = scoreContext.score.hiders.find(id); it != scoreContext.score.hiders.end())
				{
					const auto& h = it->second;
					items.push_back({ false, h.lane, h.width, h.tick, getNoteYPosFromTick(h.tick) });
				}
			}
		}
		else if (pasting)
		{
			const int offsetTicks = scoreContext.pasteData.offsetTicks;
			const int offsetLane = scoreContext.pasteData.offsetLane;
			for (const auto& [_, n] : scoreContext.pasteData.notes)
			{
				items.push_back({ true, n.lane + offsetLane, n.width, n.tick + offsetTicks, getNoteYPosFromTick(n.tick + offsetTicks) });
			}
			for (const auto& [_, sc] : scoreContext.pasteData.speedChanges)
			{
				items.push_back({ false, sc.lane + offsetLane, sc.width, sc.tick + offsetTicks, getNoteYPosFromTick(sc.tick + offsetTicks) });
			}
			for (const auto& [_, ts] : scoreContext.pasteData.timeSkips)
			{
				items.push_back({ false, ts.lane + offsetLane, ts.width, ts.tick + offsetTicks, getNoteYPosFromTick(ts.tick + offsetTicks) });
			}
			for (const auto& [_, h] : scoreContext.pasteData.hiders)
			{
				items.push_back({ false, h.lane + offsetLane, h.width, h.tick + offsetTicks, getNoteYPosFromTick(h.tick + offsetTicks) });
			}
		}

		if (items.empty())
			return;

		const float topFrustumY = position.y + size.y;
		const float bottomFrustumY = position.y;

		std::vector<DragItem> topItems;
		std::vector<DragItem> bottomItems;

		for (const auto& item : items)
		{
			if (item.y > topFrustumY)
				topItems.push_back(item);
			else if (item.y < bottomFrustumY)
				bottomItems.push_back(item);
		}

		const auto whiteTexture = std::ranges::find(std::as_const(ResourceManager::app_textures), "timeline_note_drag_indicator", &Texture::getName);
		const auto redTexture = std::ranges::find(std::as_const(ResourceManager::app_textures), "timeline_modifier_drag_indicator", &Texture::getName);

		if (whiteTexture == ResourceManager::app_textures.cend() || redTexture == ResourceManager::app_textures.cend())
			return;

		auto renderIndicatorsForGroup = [&](const std::vector<DragItem>& group, bool isTop)
		{
			if (group.empty())
				return;

			bool hasNotes = false;
			float minNoteLane = 1e9f, maxNoteLane = -1e9f;
			bool hasModifiers = false;
			float minModLane = 1e9f, maxModLane = -1e9f;

			for (const auto& item : group)
			{
				if (item.isNote)
				{
					hasNotes = true;
					minNoteLane = std::min(minNoteLane, item.lane);
					maxNoteLane = std::max(maxNoteLane, item.lane + item.width - 1.0f);
				}
				else
				{
					hasModifiers = true;
					minModLane = std::min(minModLane, item.lane);
					maxModLane = std::max(maxModLane, item.lane + item.width - 1.0f);
				}
			}

			const Vector2 arrowSize{ laneWidth * 1.1f, laneWidth * 1.3f };
			const float yPos = isTop ? (position.y + size.y - 18.0f) : (position.y + 18.0f);
			const float rotation = isTop ? 0.0f : 180.0f;
			const int zIndex = 200;

			std::vector<std::pair<float, bool>> lanesToDraw;

			if (hasNotes)
			{
				lanesToDraw.push_back({ minNoteLane, true });
				if (maxNoteLane > minNoteLane)
				{
					lanesToDraw.push_back({ maxNoteLane, true });
				}

				if (hasModifiers)
				{
					if (minModLane < minNoteLane)
					{
						lanesToDraw.push_back({ minModLane, false });
					}
					if (maxModLane > maxNoteLane)
					{
						lanesToDraw.push_back({ maxModLane, false });
					}
				}
			}
			else if (hasModifiers)
			{
				lanesToDraw.push_back({ minModLane, false });
				if (maxModLane > minModLane)
				{
					lanesToDraw.push_back({ maxModLane, false });
				}
			}

			for (const auto& [lane, isWhite] : lanesToDraw)
			{
				const float xPos = laneToPosition(lane) + laneWidth * 0.5f;
				const Texture& tex = isWhite ? *whiteTexture : *redTexture;
				scoreRenderer->drawSprite({ xPos, yPos }, rotation, arrowSize, AnchorType::MiddleCenter, tex, 0, { 1.0f, 1.0f, 1.0f, 1.0f }, zIndex);
			}
		};

		renderIndicatorsForGroup(topItems, true);
		renderIndicatorsForGroup(bottomItems, false);
	}

	void ScoreEditorTimeline::copySelectionWithPreview(const std::string& clipboardText, CopyHistoryManager* historyManager)
	{
		int minTick = INT_MAX;
		int maxTick = INT_MIN;
		float minLane = 1e9f;
		float maxLane = -1e9f;

		for (int id : scoreContext.selectedNotes)
		{
			auto it = scoreContext.score.notes.find(id);
			if (it != scoreContext.score.notes.end())
			{
				minTick = std::min(minTick, it->second.tick);
				maxTick = std::max(maxTick, it->second.tick);
				minLane = std::min(minLane, it->second.lane);
				maxLane = std::max(maxLane, it->second.lane + it->second.width);
			}
		}

		for (int id : scoreContext.selectedSpeedChanges)
		{
			auto it = scoreContext.score.speedChanges.find(id);
			if (it != scoreContext.score.speedChanges.end())
			{
				minTick = std::min(minTick, it->second.tick);
				maxTick = std::max(maxTick, it->second.tick);
				minLane = std::min(minLane, it->second.lane);
				maxLane = std::max(maxLane, it->second.lane + it->second.width);
			}
		}

		for (int id : scoreContext.selectedTimeSkips)
		{
			auto it = scoreContext.score.timeSkips.find(id);
			if (it != scoreContext.score.timeSkips.end())
			{
				minTick = std::min(minTick, it->second.tick);
				maxTick = std::max(maxTick, it->second.tick);
				minLane = std::min(minLane, it->second.lane);
				maxLane = std::max(maxLane, it->second.lane + it->second.width);
			}
		}

		for (int id : scoreContext.selectedHiders)
		{
			auto it = scoreContext.score.hiders.find(id);
			if (it != scoreContext.score.hiders.end())
			{
				minTick = std::min(minTick, it->second.tick);
				maxTick = std::max(maxTick, it->second.tick);
				minLane = std::min(minLane, it->second.lane);
				maxLane = std::max(maxLane, it->second.lane + it->second.width);
			}
		}

		if (minTick == INT_MAX)
		{
			IO::setClipboardTextAndImage(clipboardText, nullptr, 0, 0, nullptr, 0, Application::windowState.windowHandle);
			return;
		}

		const int previewWidth = 420;
		const int previewHeight = 240;

		const int marginTicks = 120;
		const int tickSpan = std::max(maxTick - minTick, 480);
		const int renderMinTick = std::max(0, minTick - marginTicks);
		const int renderMaxTick = std::max(renderMinTick + tickSpan, maxTick + marginTicks);

		const auto origPos = position;
		const auto origSize = size;
		const auto origOffset = offset;
		const auto origVisOffset = visualOffset;
		const auto origLaneOffset = laneOffset;
		const auto origLaneWidth = laneWidth;
		const auto origZoom = zoom;

		position = ImVec2(0.0f, 0.0f);
		size = ImVec2(static_cast<float>(previewWidth), static_cast<float>(previewHeight));

		const int laneExtension = scoreContext.score.metadata.laneExtension;
		const int minL = -2 - laneExtension;
		const int maxL = NUM_LANES + 2 + laneExtension;
		const int totalLanes = maxL - minL;

		laneWidth = size.x / static_cast<float>(totalLanes);
		laneOffset = -minL * laneWidth;

		const float duration = accumulateDuration(renderMaxTick, TICKS_PER_BEAT, scoreContext.score.tempoChanges) -
		                       accumulateDuration(renderMinTick, TICKS_PER_BEAT, scoreContext.score.tempoChanges);
		if (duration > 0.0f)
		{
			zoom = (size.y - 40.0f) / (duration * 960.0f * UNIT_HEIGHT);
		}
		else
		{
			zoom = 1.0f;
		}
		visualOffset = offset = tickToPosition(renderMinTick) - 20.0f + size.y;

		Framebuffer previewFbo(previewWidth, previewHeight);
		previewFbo.bind();
		glViewport(0, 0, previewWidth, previewHeight);
		glEnable(GL_FRAMEBUFFER_SRGB);
		previewFbo.clear();

		Shader* const shader = ResourceManager::app_shaders[0];
		shader->use();
		shader->setMatrix4("projection", camera.getOffCenterOrthographicProjection(0, size.x, 0, size.y));

		scoreRenderer->beginBatch();
		const int whiteTexIdx = ResourceManager::getTexture("white");
		if (whiteTexIdx != -1)
		{
			const auto& whiteTex = ResourceManager::app_textures[whiteTexIdx];

			// Background base
			scoreRenderer->drawRectangle({ 0.0f, 0.0f }, { size.x, size.y }, whiteTex, 0.0f, 1.0f, 0.0f, 1.0f, Color(0.12f, 0.12f, 0.14f, 1.0f), -100);

			// Lanes including red modifier lanes
			for (int l = minL; l < maxL; ++l)
			{
				float lx = laneToPosition(l);
				bool isModifierLane = (l < 0 || l >= NUM_LANES);
				Color col;
				if (isModifierLane)
				{
					if (std::abs(l) % 2 == 0)
					{
						col = Color(config.speedChangeLaneColor1.r, config.speedChangeLaneColor1.g, config.speedChangeLaneColor1.b, 0.85f);
					}
					else
					{
						col = Color(config.speedChangeLaneColor2.r, config.speedChangeLaneColor2.g, config.speedChangeLaneColor2.b, 0.85f);
					}
				}
				else
				{
					bool isBoldLane = !(l & 1);
					bool isMainLane = (l + 2) % 4 == 0;
					if (isMainLane)
					{
						col = Color(config.mainLaneColor.r, config.mainLaneColor.g, config.mainLaneColor.b, 0.9f);
					}
					else if (isBoldLane)
					{
						col = Color(config.laneColor.r, config.laneColor.g, config.laneColor.b, 0.9f);
					}
					else
					{
						col = Color(config.subLaneColor.r, config.subLaneColor.g, config.subLaneColor.b, 0.9f);
					}
				}
				scoreRenderer->drawRectangle({ lx, 0 }, { laneWidth, size.y }, whiteTex, 0, 1, 0, 1, col, -90);
				scoreRenderer->drawRectangle({ lx, 0 }, { 1.0f, size.y }, whiteTex, 0, 1, 0, 1, Color(0.30f, 0.30f, 0.32f, 0.4f), -85);
			}

			// Grid lines (measures and beats)
			int startMeas = accumulateMeasures(renderMinTick, TICKS_PER_BEAT, scoreContext.score.timeSignatures);
			int firstTick = measureToTicks(startMeas, TICKS_PER_BEAT, scoreContext.score.timeSignatures);
			int endTick = renderMaxTick;

			float gridX1 = laneToPosition(minL);
			float gridW = laneToPosition(maxL) - gridX1;

			int tsIdx = findTimeSignature(startMeas, scoreContext.score.timeSignatures);
			int ticksPerMeasure = beatsPerMeasure(scoreContext.score.timeSignatures[tsIdx]) * TICKS_PER_BEAT;
			int beatTicks = ticksPerMeasure / std::max(1, scoreContext.score.timeSignatures[tsIdx].numerator);

			for (int tick = firstTick; tick <= endTick; tick += beatTicks)
			{
				float y = getNoteYPosFromTick(tick);
				if (y >= 0 && y <= size.y)
				{
					int measOfTick = accumulateMeasures(tick, TICKS_PER_BEAT, scoreContext.score.timeSignatures);
					bool isMeasure = (tick == measureToTicks(measOfTick, TICKS_PER_BEAT, scoreContext.score.timeSignatures));
					if (isMeasure)
					{
						scoreRenderer->drawRectangle({ gridX1, y - 1.0f }, { gridW, 2.0f }, whiteTex, 0, 1, 0, 1, Color(0.85f, 0.85f, 0.88f, 0.85f), -75);
					}
					else
					{
						scoreRenderer->drawRectangle({ gridX1, y - 0.5f }, { gridW, 1.0f }, whiteTex, 0, 1, 0, 1, Color(0.50f, 0.50f, 0.52f, 0.50f), -78);
					}
				}
			}
		}

		// Hold connectors
		for (const auto& [id, hold] : scoreContext.score.holdNotes)
		{
			if (scoreContext.selectedNotes.contains(hold.hold_start.ID) ||
			    scoreContext.selectedNotes.contains(hold.hold_end.ID))
			{
				drawHoldNote(scoreContext.score.notes, hold, Color(1.0f, 1.0f, 1.0f, 1.0f), -1, 0, 0, false, true, false);
			}
		}

		// Notes
		for (const int id : scoreContext.selectedNotes)
		{
			auto it = scoreContext.score.notes.find(id);
			if (it != scoreContext.score.notes.end())
			{
				drawNote(it->second, Color(1.0f, 1.0f, 1.0f, 1.0f), 0, 0, true, false);
			}
		}

		// Hold notes on top
		for (const auto& [id, hold] : scoreContext.score.holdNotes)
		{
			if (scoreContext.selectedNotes.contains(hold.hold_start.ID) ||
			    scoreContext.selectedNotes.contains(hold.hold_end.ID))
			{
				drawHoldNote(scoreContext.score.notes, hold, Color(1.0f, 1.0f, 1.0f, 1.0f), -1, 0, 0, true, false, false);
			}
		}

		// Speed changes
		for (const int id : scoreContext.selectedSpeedChanges)
		{
			auto it = scoreContext.score.speedChanges.find(id);
			if (it != scoreContext.score.speedChanges.end())
			{
				drawSpeedChangeNote(it->second, Color(1.0f, 1.0f, 1.0f, 1.0f), 0, 0, true, false);
			}
		}

		// Time skips
		for (const int id : scoreContext.selectedTimeSkips)
		{
			auto it = scoreContext.score.timeSkips.find(id);
			if (it != scoreContext.score.timeSkips.end())
			{
				drawTimeSkipNote(it->second, Color(1.0f, 1.0f, 1.0f, 1.0f), 0, 0, true, false);
			}
		}

		// Hiders
		for (const int id : scoreContext.selectedHiders)
		{
			auto it = scoreContext.score.hiders.find(id);
			if (it != scoreContext.score.hiders.end())
			{
				drawHiderNote(it->second, Color(1.0f, 1.0f, 1.0f, 1.0f), 0, 0, true, false);
			}
		}

		scoreRenderer->endBatch();
		glDisable(GL_FRAMEBUFFER_SRGB);

		std::vector<uint8_t> pixels(previewWidth * previewHeight * 4);
		glReadPixels(0, 0, previewWidth, previewHeight, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());

		glBindFramebuffer(GL_FRAMEBUFFER, 0);

		position = origPos;
		size = origSize;
		offset = origOffset;
		visualOffset = origVisOffset;
		laneOffset = origLaneOffset;
		laneWidth = origLaneWidth;
		zoom = origZoom;

		// Convert BGRA (bottom-up) to RGBA for PNG and texture
		std::vector<uint8_t> bottomUpRgba(previewWidth * previewHeight * 4);
		std::vector<uint8_t> topDownRgba(previewWidth * previewHeight * 4);
		for (int y = 0; y < previewHeight; ++y)
		{
			const uint8_t* srcRow = &pixels[y * previewWidth * 4];
			uint8_t* dstBottomUpRow = &bottomUpRgba[y * previewWidth * 4];
			uint8_t* dstTopDownRow = &topDownRgba[(previewHeight - 1 - y) * previewWidth * 4];
			for (int x = 0; x < previewWidth; ++x)
			{
				uint8_t r = srcRow[x * 4 + 2];
				uint8_t g = srcRow[x * 4 + 1];
				uint8_t b = srcRow[x * 4 + 0];
				uint8_t a = srcRow[x * 4 + 3];

				dstBottomUpRow[x * 4 + 0] = r;
				dstBottomUpRow[x * 4 + 1] = g;
				dstBottomUpRow[x * 4 + 2] = b;
				dstBottomUpRow[x * 4 + 3] = a;

				dstTopDownRow[x * 4 + 0] = r;
				dstTopDownRow[x * 4 + 1] = g;
				dstTopDownRow[x * 4 + 2] = b;
				dstTopDownRow[x * 4 + 3] = a;
			}
		}

		int pngLen = 0;
		unsigned char* pngData = stbi_write_png_to_mem(topDownRgba.data(), previewWidth * 4, previewWidth, previewHeight, 4, &pngLen);

		IO::setClipboardTextAndImage(clipboardText, pixels.data(), previewWidth, previewHeight, pngData, static_cast<size_t>(pngLen), Application::windowState.windowHandle);

		if (historyManager)
		{
			nlohmann::json selectionData;
			try
			{
				size_t newlinePos = clipboardText.find('\n');
				std::string jsonStr = (newlinePos != std::string::npos) ? clipboardText.substr(newlinePos + 1) : clipboardText;
				selectionData = nlohmann::json::parse(jsonStr);
			}
			catch (...)
			{
			}
			historyManager->addEntry(scoreContext.getSelectionStats(), selectionData, bottomUpRgba.data(), previewWidth, previewHeight, config.maxCopyHistoryEntries, minTick);
		}

		if (pngData)
		{
			STBIW_FREE(pngData);
		}
	}

} // namespace MikuMikuWorld
