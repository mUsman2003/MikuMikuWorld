#include <algorithm>

#include "ApplicationConfiguration.h"
#include "Score.h"
#include "ScoreStats.h"
#include "Utilities.h"

namespace MikuMikuWorld
{
	float ScoreStats::getSonolusAvgDiff(const float npm) const
	{
		if (npm <= 0 ||
			std::isinf(npm) ||
			std::isnan(npm))
		{
			// Error handling
			return AVG_DIFF_UNDER_THRESHOLD;
		}

		return npm < AVG_DIFF_THRESHOLD ? AVG_DIFF_UNDER_THRESHOLD : -44.f + 12.2f * std::log(npm);
	}

	ScoreStats::ScoreStats()
	{
		resetStats();
	}

	void ScoreStats::resetStats()
	{
		taps = taps_from_start = taps_in_segment = 0u;
		flicks = flicks_from_start = flicks_in_segment = 0u;
		holds = holds_from_start = holds_in_segment = 0u;
		ticks = ticks_from_start = ticks_in_segment = 0u;
		speed_changes = speed_changes_from_start = speed_changes_in_segment = 0u;
		speed_changes_only = speed_changes_only_from_start = speed_changes_only_in_segment = 0u;
		time_skips = time_skips_from_start = time_skips_in_segment = 0u;
		note_hiders = note_hiders_from_start = note_hiders_in_segment = 0u;
		connector_hiders = connector_hiders_from_start = connector_hiders_in_segment = 0u;
		hidden_notes = hidden_notes_from_start = hidden_notes_in_segment = 0u;
		sublayers = sublayers_from_start = sublayers_in_segment = 0u;
		total = total_from_start = total_in_segment = 0u;
		combo = combo_from_start = combo_in_segment = 0u;
		npm = npm_from_start = npm_in_segment = 0.f;
		avg_diff = avg_diff_from_start = avg_diff_in_segment = 0.f;
		hardest_segm = easiest_segm = 0.f;
	}

	void ScoreStats::calculateStats(const Score &score, const int cursorTick)
	{
		if (score.notes.empty() && score.speedChanges.empty())
		{
			resetStats();
			return;
		}

		if (score.notes.empty())
		{
			taps = taps_from_start = taps_in_segment = 0u;
			flicks = flicks_from_start = flicks_in_segment = 0u;
			holds = holds_from_start = holds_in_segment = 0u;
			ticks = ticks_from_start = ticks_in_segment = 0u;
			combo = combo_from_start = combo_in_segment = 0u;
			npm = npm_from_start = npm_in_segment = 0.f;
			avg_diff = avg_diff_from_start = avg_diff_in_segment = 0.f;
			hardest_segm = easiest_segm = 0.f;

			speed_changes = score.speedChanges.size() + score.timeSkips.size() + score.hiders.size();

			speed_changes_from_start = std::ranges::count_if(score.speedChanges, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; }) +
				std::ranges::count_if(score.timeSkips, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; }) +
				std::ranges::count_if(score.hiders, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; });

			speed_changes_only = score.speedChanges.size();
			speed_changes_only_from_start = std::ranges::count_if(score.speedChanges, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; });

			time_skips = score.timeSkips.size();
			time_skips_from_start = std::ranges::count_if(score.timeSkips, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; });

			note_hiders = std::ranges::count_if(score.hiders, [](const auto &h) { return !h.second.isConnector; });
			note_hiders_from_start = std::ranges::count_if(score.hiders, [cursorTick](const auto &h) { return !h.second.isConnector && h.second.tick <= cursorTick; });

			connector_hiders = std::ranges::count_if(score.hiders, [](const auto &h) { return h.second.isConnector; });
			connector_hiders_from_start = std::ranges::count_if(score.hiders, [cursorTick](const auto &h) { return h.second.isConnector && h.second.tick <= cursorTick; });

			hidden_notes = hidden_notes_from_start = hidden_notes_in_segment = 0u;

			int lowerWaypointTick = 0;
			int upperWaypointTick = INT_MAX;
			if (!score.waypoints.empty())
			{
				const auto belowWaypoint = std::ranges::max_element(score.waypoints, [cursorTick](const auto &current_max, const auto &current_waypoint)
				{
					return current_waypoint.tick > current_max.tick &&
						current_waypoint.tick <= cursorTick;
				});
				lowerWaypointTick = belowWaypoint != score.waypoints.cend() ? belowWaypoint->tick : 0;
				const auto aboveWaypoint = belowWaypoint != score.waypoints.cend() ? belowWaypoint + 1 : score.waypoints.cend();
				upperWaypointTick = aboveWaypoint != score.waypoints.cend() ? aboveWaypoint->tick : INT_MAX;
			}

			speed_changes_in_segment = std::ranges::count_if(score.speedChanges, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; }) +
				std::ranges::count_if(score.timeSkips, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; }) +
				std::ranges::count_if(score.hiders, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; });

			speed_changes_only_in_segment = std::ranges::count_if(score.speedChanges, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; });
			time_skips_in_segment = std::ranges::count_if(score.timeSkips, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; });
			note_hiders_in_segment = std::ranges::count_if(score.hiders, [lowerWaypointTick, upperWaypointTick](const auto &h) { return !h.second.isConnector && h.second.tick >= lowerWaypointTick && h.second.tick < upperWaypointTick; });
			connector_hiders_in_segment = std::ranges::count_if(score.hiders, [lowerWaypointTick, upperWaypointTick](const auto &h) { return h.second.isConnector && h.second.tick >= lowerWaypointTick && h.second.tick < upperWaypointTick; });

			sublayers = sublayers_from_start = sublayers_in_segment = 0u;
			for (uint8_t subId : score.sublayers)
			{
				int minModTick = INT_MAX;
				for (const auto &[_, sc] : score.speedChanges)
				{
					if (sc.sublayer_id == subId && sc.tick < minModTick)
						minModTick = sc.tick;
				}
				for (const auto &[_, ts] : score.timeSkips)
				{
					if (ts.sublayer_id == subId && ts.tick < minModTick)
						minModTick = ts.tick;
				}
				for (const auto &[_, h] : score.hiders)
				{
					if (h.sublayer_id == subId && h.tick < minModTick)
						minModTick = h.tick;
				}
				if (minModTick != INT_MAX)
				{
					sublayers++;
					if (minModTick <= cursorTick) sublayers_from_start++;
					if (minModTick >= lowerWaypointTick && minModTick < upperWaypointTick) sublayers_in_segment++;
				}
			}

			total = speed_changes;
			total_from_start = speed_changes_from_start;
			total_in_segment = speed_changes_in_segment;
			return;
		}

		// The lowest and respectively highest-placed note on the chart
		const auto [lowestNote, highestNote] = std::ranges::minmax_element(score.notes, {}, [](const auto &note)
		{
			return note.second.tick;
		});

		// Extend the waypoints list with virtual ones at the tick of the downmost note and at the tick of the upmost note for easy metrics calculation
		auto extendedWaypoints = score.waypoints;
		if (extendedWaypoints.empty() || extendedWaypoints.front().tick > lowestNote->second.tick)
		{
			// Only add this one if there're notes below the downmost waypoint
			extendedWaypoints.insert(extendedWaypoints.begin(), {.waypoint_name = "Dummy beginning waypoint", .tick = lowestNote->second.tick});
		}
		if (extendedWaypoints.empty() || extendedWaypoints.back().tick < highestNote->second.tick)
		{
			// Only add this one if there're notes above the upmost waypoint
			extendedWaypoints.emplace_back(Waypoint{.waypoint_name = "Dummy ending waypoint", .tick = highestNote->second.tick});
		}

		const auto belowWaypoint = std::ranges::max_element(extendedWaypoints, [cursorTick](const auto &current_max, const auto &current_waypoint)
		{
			return current_waypoint.tick > current_max.tick &&
				current_waypoint.tick <= cursorTick;
		});

		auto lowerWaypointTick = belowWaypoint != extendedWaypoints.cend() ? belowWaypoint->tick : 0;

		// This works because waypoints are always sorted ascendingly by tick
		const auto aboveWaypoint = belowWaypoint != extendedWaypoints.cend() ? belowWaypoint + 1 : extendedWaypoints.cend();

		auto upperWaypointTick = aboveWaypoint != extendedWaypoints.cend() ? aboveWaypoint->tick : INT_MAX;

		if (upperWaypointTick == INT_MAX)
		{
			upperWaypointTick = lowerWaypointTick;

			if (belowWaypoint != extendedWaypoints.cbegin())
			{
				lowerWaypointTick = (belowWaypoint - 1)->tick;
			}
		}

		taps = std::ranges::count_if(score.notes, [](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::Tap;
		});

		taps_from_start = std::ranges::count_if(score.notes, [cursorTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::Tap &&
				note.tick <= cursorTick;
		});

		taps_in_segment = std::ranges::count_if(score.notes, [lowerWaypointTick, upperWaypointTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::Tap &&
				note.tick >= lowerWaypointTick &&
				note.tick < upperWaypointTick;
		});

		holds = std::ranges::count_if(score.notes, [score](const auto &n)
		{
			return n.second.isHoldStart(score.holdNotes);
		});

		holds_from_start = std::ranges::count_if(score.notes, [cursorTick, score](const auto &n)
		{
			const Note &note = n.second;
			return note.isHoldStart(score.holdNotes) &&
				note.tick <= cursorTick;
		});

		holds_in_segment = std::ranges::count_if(score.notes, [lowerWaypointTick, upperWaypointTick, score](const auto &n)
		{
			const Note &note = n.second;
			return note.isHoldStart(score.holdNotes) &&
				note.tick >= lowerWaypointTick &&
				note.tick < upperWaypointTick;
		});

		const auto hold_ends = std::ranges::count_if(score.notes, [](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::HoldEnd && note.getStepType() != HoldStepType::Hidden;
		});

		const auto hold_ends_from_start = std::ranges::count_if(score.notes, [cursorTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::HoldEnd && note.getStepType() != HoldStepType::Hidden && note.tick <= cursorTick;
		});

		const auto hold_ends_in_segment = std::ranges::count_if(score.notes, [lowerWaypointTick, upperWaypointTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::HoldEnd && note.getStepType() != HoldStepType::Hidden &&
				note.tick >= lowerWaypointTick && note.tick < upperWaypointTick;
		});

		const auto normal_non_flick_mids = std::ranges::count_if(score.notes, [](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::HoldMid && note.getStepType() != HoldStepType::Hidden;
		});

		const auto normal_non_flick_mids_from_start = std::ranges::count_if(score.notes, [cursorTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::HoldMid && note.getStepType() != HoldStepType::Hidden && note.tick <= cursorTick;
		});

		const auto normal_non_flick_mids_in_segment = std::ranges::count_if(score.notes, [lowerWaypointTick, upperWaypointTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getType() == NoteType::HoldMid && note.getStepType() != HoldStepType::Hidden &&
				note.tick >= lowerWaypointTick && note.tick < upperWaypointTick;
		});

		hidden_notes = std::ranges::count_if(score.notes, [](const auto &n)
		{
			return n.second.getStepType() == HoldStepType::Hidden;
		});

		hidden_notes_from_start = std::ranges::count_if(score.notes, [cursorTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getStepType() == HoldStepType::Hidden && note.tick <= cursorTick;
		});

		hidden_notes_in_segment = std::ranges::count_if(score.notes, [lowerWaypointTick, upperWaypointTick](const auto &n)
		{
			const Note &note = n.second;
			return note.getStepType() == HoldStepType::Hidden &&
				note.tick >= lowerWaypointTick && note.tick < upperWaypointTick;
		});

		ticks = hold_ends + normal_non_flick_mids;

		ticks_from_start = hold_ends_from_start + normal_non_flick_mids_from_start;

		ticks_in_segment = hold_ends_in_segment + normal_non_flick_mids_in_segment;

		flicks = std::ranges::count_if(score.notes, [](const auto &n)
		{
			return n.second.isFlick();
		});

		flicks_from_start = std::ranges::count_if(score.notes, [cursorTick](const auto &n)
		{
			const Note &note = n.second;
			return note.isFlick() &&
				note.tick <= cursorTick;
		});

		flicks_in_segment = std::ranges::count_if(score.notes, [lowerWaypointTick, upperWaypointTick](const auto &n)
		{
			const Note &note = n.second;
			return note.isFlick() &&
				note.tick >= lowerWaypointTick &&
				note.tick < upperWaypointTick;
		});

		speed_changes = score.speedChanges.size() + score.timeSkips.size() + score.hiders.size();

		speed_changes_from_start = std::ranges::count_if(score.speedChanges, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; }) +
			std::ranges::count_if(score.timeSkips, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; }) +
			std::ranges::count_if(score.hiders, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; });

		speed_changes_in_segment = std::ranges::count_if(score.speedChanges, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; }) +
			std::ranges::count_if(score.timeSkips, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; }) +
			std::ranges::count_if(score.hiders, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; });

		speed_changes_only = score.speedChanges.size();
		speed_changes_only_from_start = std::ranges::count_if(score.speedChanges, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; });
		speed_changes_only_in_segment = std::ranges::count_if(score.speedChanges, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; });

		time_skips = score.timeSkips.size();
		time_skips_from_start = std::ranges::count_if(score.timeSkips, [cursorTick](const auto &s) { return s.second.tick <= cursorTick; });
		time_skips_in_segment = std::ranges::count_if(score.timeSkips, [lowerWaypointTick, upperWaypointTick](const auto &s) { return s.second.tick >= lowerWaypointTick && s.second.tick < upperWaypointTick; });

		note_hiders = std::ranges::count_if(score.hiders, [](const auto &h) { return !h.second.isConnector; });
		note_hiders_from_start = std::ranges::count_if(score.hiders, [cursorTick](const auto &h) { return !h.second.isConnector && h.second.tick <= cursorTick; });
		note_hiders_in_segment = std::ranges::count_if(score.hiders, [lowerWaypointTick, upperWaypointTick](const auto &h) { return !h.second.isConnector && h.second.tick >= lowerWaypointTick && h.second.tick < upperWaypointTick; });

		connector_hiders = std::ranges::count_if(score.hiders, [](const auto &h) { return h.second.isConnector; });
		connector_hiders_from_start = std::ranges::count_if(score.hiders, [cursorTick](const auto &h) { return h.second.isConnector && h.second.tick <= cursorTick; });
		connector_hiders_in_segment = std::ranges::count_if(score.hiders, [lowerWaypointTick, upperWaypointTick](const auto &h) { return h.second.isConnector && h.second.tick >= lowerWaypointTick && h.second.tick < upperWaypointTick; });

		sublayers = 0u;
		sublayers_from_start = 0u;
		sublayers_in_segment = 0u;
		for (uint8_t subId : score.sublayers)
		{
			int minNonModTick = INT_MAX;
			int minModTick = INT_MAX;

			for (const auto &[_, n] : score.notes)
			{
				if (n.sublayer_id == subId)
				{
					if (n.tick < minNonModTick)
						minNonModTick = n.tick;
				}
			}

			if (minNonModTick == INT_MAX)
			{
				for (const auto &[_, sc] : score.speedChanges)
				{
					if (sc.sublayer_id == subId && sc.tick < minModTick)
						minModTick = sc.tick;
				}
				for (const auto &[_, ts] : score.timeSkips)
				{
					if (ts.sublayer_id == subId && ts.tick < minModTick)
						minModTick = ts.tick;
				}
				for (const auto &[_, h] : score.hiders)
				{
					if (h.sublayer_id == subId && h.tick < minModTick)
						minModTick = h.tick;
				}
			}

			int refTick = (minNonModTick != INT_MAX) ? minNonModTick : minModTick;
			if (refTick != INT_MAX)
			{
				sublayers++;
				if (refTick <= cursorTick)
					sublayers_from_start++;
				if (refTick >= lowerWaypointTick && refTick < upperWaypointTick)
					sublayers_in_segment++;
			}
		}

		total = score.notes.size() + speed_changes;
		total_from_start = std::ranges::count_if(score.notes, [cursorTick](const auto &n)
		{
			return n.second.tick <= cursorTick;
		}) + speed_changes_from_start;
		total_in_segment = std::ranges::count_if(score.notes, [lowerWaypointTick, upperWaypointTick](const auto &n)
		{
			return n.second.tick >= lowerWaypointTick &&
				n.second.tick < upperWaypointTick;
		}) + speed_changes_in_segment;

		combo = (total - speed_changes) - hidden_notes;
		combo_from_start = (total_from_start - speed_changes_from_start) - hidden_notes_from_start;
		combo_in_segment = (total_in_segment - speed_changes_in_segment) - hidden_notes_in_segment;

		// Time of the highest-placed note on the chart (in seconds)
		const auto maxSeconds = accumulateDuration(highestNote->second.tick, TICKS_PER_BEAT, score.tempoChanges);

		// The normal non-flick mids need to be weighted, so, since they're already counted in:
		// - first remove them
		// - then re-add them weighted
		npm = (combo - normal_non_flick_mids + config.hold_mid_npm_weight * normal_non_flick_mids) / maxSeconds * 60u;

		const auto cursorSeconds = accumulateDuration(cursorTick, TICKS_PER_BEAT, score.tempoChanges);

		if (!Utilities::fp_eq(cursorSeconds, 0.f))
		{
			npm_from_start = (combo_from_start - normal_non_flick_mids_from_start + config.hold_mid_npm_weight * normal_non_flick_mids_from_start) / cursorSeconds * 60u;
		}

		if (upperWaypointTick != lowerWaypointTick)
		{
			const auto lowerWaypointSeconds = accumulateDuration(lowerWaypointTick, TICKS_PER_BEAT, score.tempoChanges);
			const auto upperWaypointSeconds = accumulateDuration(upperWaypointTick, TICKS_PER_BEAT, score.tempoChanges);
			npm_in_segment = (combo_in_segment - normal_non_flick_mids_in_segment + config.hold_mid_npm_weight * normal_non_flick_mids_in_segment) / (upperWaypointSeconds - lowerWaypointSeconds) * 60u;
		}

		avg_diff = getSonolusAvgDiff(npm);
		avg_diff_from_start = getSonolusAvgDiff(npm_from_start);
		avg_diff_in_segment = getSonolusAvgDiff(npm_in_segment);

		easiest_segm = std::numeric_limits<decltype(easiest_segm)>::max();
		hardest_segm = 0.f;

		for (uint8_t i = 0; i < extendedWaypoints.size() - 1; i++)
		{
			const auto segment_normal_non_flick_mids = std::ranges::count_if(score.notes, [&extendedWaypoints, &score, i](const auto &n)
			{
				const Note &note = n.second;

				if (note.tick >= extendedWaypoints[i + 1].tick ||
					note.tick < extendedWaypoints[i].tick)
				{
					return false;
				}

				if (note.getType() != NoteType::HoldMid)
				{
					return false;
				}

				const auto holdID = note.parentID;
				if (!score.holdNotes.contains(holdID))
				{
					return false;
				}
				const auto &holdNote = score.holdNotes.at(holdID);
				const auto holdStep = std::ranges::find(holdNote.steps, note.ID, &HoldStep::ID);
				return holdStep != holdNote.steps.cend() ? holdStep->step_type != HoldStepType::Hidden : false;
			});

			const auto segmentCombo = std::ranges::count_if(score.notes, [&extendedWaypoints, &score, i](const auto &n)
			{
				const Note &note = n.second;

				if (note.tick >= extendedWaypoints[i + 1].tick ||
					note.tick < extendedWaypoints[i].tick)
				{
					return false;
				}

				if (note.getType() == NoteType::HoldMid)
				{
					const auto holdID = note.parentID;
					if (!score.holdNotes.contains(holdID))
					{
						return false;
					}
					const auto &holdNote = score.holdNotes.at(holdID);
					const auto holdStep = std::ranges::find(holdNote.steps, note.ID, &HoldStep::ID);
					return holdStep != holdNote.steps.cend() ? holdStep->step_type != HoldStepType::Hidden : false;
				}

				return true;
			});

			const auto lowerWaypointSeconds = accumulateDuration(extendedWaypoints[i].tick, TICKS_PER_BEAT, score.tempoChanges);
			const auto upperWaypointSeconds = accumulateDuration(extendedWaypoints[i + 1].tick, TICKS_PER_BEAT, score.tempoChanges);
			const auto segmentNpM = extendedWaypoints[i].tick == extendedWaypoints[i + 1].tick ? 0.f : (segmentCombo - segment_normal_non_flick_mids + config.hold_mid_npm_weight * segment_normal_non_flick_mids) / (upperWaypointSeconds - lowerWaypointSeconds) * 60u;
			const auto segmentAvgDiff = getSonolusAvgDiff(segmentNpM);

			if (easiest_segm > segmentAvgDiff)
			{
				easiest_segm = segmentAvgDiff;
			}

			if (hardest_segm < segmentAvgDiff)
			{
				hardest_segm = segmentAvgDiff;
			}
		}
	} // calculateStats
} // namespace
