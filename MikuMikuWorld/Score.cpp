#include <algorithm>
#include <utility>
#include <fstream>
#include <string>
#include <cmath>
#include <unordered_map>

#define CPPHTTPLIB_ZLIB_SUPPORT
#include <cpp-httplib/httplib.h>

#include "Score.h"
#include "JsonIO.h"
#include "IO.h"
#include "Constants.h"
#include "ApplicationConfiguration.h"

using namespace IO;
using namespace std::string_literals;

namespace MikuMikuWorld
{
	static int safeStoi(const std::string& str, int defaultValue = 0)
	{
		if (str.empty()) return defaultValue;
		try
		{
			size_t pos = 0;
			while (pos < str.size() && !std::isdigit(static_cast<unsigned char>(str[pos])) && str[pos] != '-')
			{
				pos++;
			}
			if (pos >= str.size()) return defaultValue;
			return std::stoi(str.substr(pos));
		}
		catch (...)
		{
			return defaultValue;
		}
	}

	static inline float roundFloat(float val, int decimals = 6)
	{
		float scale = std::pow(10.0f, decimals);
		float rounded = std::round(val * scale) / scale;
		if (std::abs(rounded) < 1e-7f)
			return 0.0f;
		return rounded;
	}

	static inline int beatToTick(double beat)
	{
		return static_cast<int>(std::llround(beat * static_cast<double>(TICKS_PER_BEAT)));
	}

	static inline double tickToBeat(int tick)
	{
		return static_cast<double>(tick) / static_cast<double>(TICKS_PER_BEAT);
	}

	struct SerializedSpeedChange
	{
		int tick{};
		float speed{1.0f};
		bool interpolation{false};
		bool speedProduct{false};
		bool speedAddition{false};
		bool isExplicit{false};
		int originalID{-1};
		float lane{0.0f};
		float width{1.0f};
		float originalTimescale{1.0f};
		int marker{0};
		std::string comment;
		std::string name;
	};

	static float getSpeedLimit(const std::vector<SpeedChange>& scs, int tick, bool left, float defaultVal = 1.0f)
	{
		if (scs.empty()) return defaultVal;
		if (tick < scs.front().tick) return defaultVal;

		auto it = std::upper_bound(scs.begin(), scs.end(), tick,
			[](int t, const SpeedChange& sc) { return t < sc.tick; });
		auto active = std::prev(it);

		if (left)
		{
			if (active->tick == tick && active != scs.begin())
			{
				auto prev_active = std::prev(active);
				if (prev_active->interpolation)
				{
					float ratio = static_cast<float>(tick - prev_active->tick) / (active->tick - prev_active->tick);
					return std::lerp(prev_active->speed, active->speed, ratio);
				}
				return prev_active->speed;
			}
		}

		if (active->interpolation && it != scs.end())
		{
			float ratio = static_cast<float>(tick - active->tick) / (it->tick - active->tick);
			return std::lerp(active->speed, it->speed, ratio);
		}
		return active->speed;
	}

	Score::Score(const bool isDefault)
	{
		if (isDefault)
		{
			// Set some defaults when creating a new score
			tempoChanges.emplace_back(Tempo());
			timeSignatures[0] = {0, 4, 4};
			layers.emplace_back(Layer{"default"});
			nextNoteID = 1;
			nextSpeedChangeID = 0;
			nextTimeSkipID = 1;
			nextSublayerID = 1;
			sublayers.clear();
		}
	}

	uint8_t Score::getNextSublayerID()
	{
		uint8_t maxId = 0;
		for (uint8_t s : sublayers)
		{
			if (s > maxId) maxId = s;
		}
		for (const auto& [_, n] : notes)
		{
			if (n.sublayer_id > maxId) maxId = n.sublayer_id;
		}
		for (const auto& [_, sc] : speedChanges)
		{
			if (sc.sublayer_id > maxId) maxId = sc.sublayer_id;
		}
		for (const auto& [_, ts] : timeSkips)
		{
			if (ts.sublayer_id > maxId) maxId = ts.sublayer_id;
		}
		for (const auto& [_, h] : hiders)
		{
			if (h.sublayer_id > maxId) maxId = h.sublayer_id;
		}

		if (nextSublayerID <= maxId)
		{
			nextSublayerID = maxId + 1;
		}
		return nextSublayerID++;
	}

	Score deserializeScore(const std::string& filename)
	{
		// Read the raw data
		const std::wstring wFilename = IO::mbToWideStr(filename);
		std::ifstream saveFile(wFilename, std::ios::binary);

		// Read the length of the string (size) from the file
		saveFile.seekg(0, std::ios::end);
		std::streamsize contentSize = saveFile.tellg();
		saveFile.seekg(0, std::ios::beg);

		// Allocate memory for the string and read the data
		char *fileContent = new char[contentSize + 1];
		saveFile.read(fileContent, contentSize);

		std::string compressedSaveFile;
		compressedSaveFile.append(fileContent, contentSize);
		delete[] fileContent;
		fileContent = nullptr;

		std::string decompressedData;
		httplib::detail::gzip_decompressor decompressor;
		const auto ret = decompressor.decompress(compressedSaveFile.c_str(), 
												 compressedSaveFile.size(),
												 [&](const char *decompressed_data, const size_t decompressed_data_len)
		{
			decompressedData.append(decompressed_data, decompressed_data_len);
			return true;
		});

		saveFile.close();

		// Start the deserialization
		Score score(false); // This is not a new score, this is an existing score we're loading from the save file, so no defaults please
		std::unordered_map<std::string, std::string> uniqueLayerNames;
		const nlohmann::json saveFileRoot = nlohmann::json::parse(decompressedData);
		const nlohmann::json entities = saveFileRoot["entities"];
		uint8_t currentLayer = 0;      // Assumption: no more than 256 layers
		std::unordered_map<uint8_t, std::string> layerHeadSpeedChanges;
		std::unordered_map<uint8_t, std::string> layerHeadNoteHiders;
		std::unordered_map<uint8_t, std::string> layerHeadConnectorHiders;
		std::unordered_map<std::string, std::string> sublayerParentMap;
		std::unordered_set<std::string> sublayerHeadSpeedChanges;
		std::unordered_set<std::string> sublayerHeadNoteHiders;
		std::unordered_set<std::string> sublayerHeadConnectorHiders;
		uint16_t currentNoteIndex = 0; // Assumption: no more than 65536 notes in a score
		std::string sEntityArchetype;
		std::string sEntityName;
		nlohmann::json jEntityData = nlohmann::json::array();
		std::unordered_map<int, nlohmann::json> headToConnector;
		std::vector<int> holdStartIDs;
		// The native type of a deserialized note
		NoteType noteType = NoteType::None;
		// This is the lane of the skip mid which is stored alongside the lane of its outline for Sonolus purposes
		auto skipLane = std::numeric_limits<float>::infinity();
		// This stores the types of all hold mids; filled when parsing a note; consumed when parsing the connectors
		std::unordered_map<int, HoldStepType> holdStepTypes;

		// First pass: Process TimeScaleGroup entities (layers and sublayers) and build next links
		std::unordered_map<std::string, std::string> entityNextMap;
		for (const auto &entity : entities)
		{
			if (!entity.contains("archetype")) continue;
			const auto arch = entity["archetype"].template get<std::string>();
			if (arch == "TimeScaleGroup" && entity.contains("name") && entity.contains("data"))
			{
				std::string grpName = entity["name"].template get<std::string>();
				const auto& d = entity["data"];
				if (!grpName.empty() && grpName[0] == 'g')
				{
					const auto note_speed = jsonIO::tryGetValueFromSonolusDataArray<float>(d, "noteSpeed", std::make_optional(-1.f));
					std::string rawName = grpName.size() > 1 ? grpName.substr(1) : grpName;
					std::string uniqueName = rawName;
					int suffix = 1;
					while (std::ranges::any_of(score.layers, [&uniqueName](const Layer& l) { return l.layer_name == uniqueName; }))
					{
						uniqueName = rawName + " (" + std::to_string(suffix++) + ")";
					}
					uniqueLayerNames[rawName] = uniqueName;
					score.layers.emplace_back(Layer
					{
						uniqueName,
						note_speed != -1.f ? std::format("{:.1f}", note_speed) : "",
					});
					uint8_t lIdx = static_cast<uint8_t>(score.layers.size() - 1);
					const auto headRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(d, "head", "");
					if (!headRef.empty()) layerHeadSpeedChanges[lIdx] = headRef;
					const auto headNoteRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(d, "headNoteHider", "");
					if (!headNoteRef.empty()) layerHeadNoteHiders[lIdx] = headNoteRef;
					const auto headConnRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(d, "headConnectorHider", "");
					if (!headConnRef.empty()) layerHeadConnectorHiders[lIdx] = headConnRef;
				}
				else if (!grpName.empty() && grpName[0] == 's')
				{
					score.sublayers.push_back(safeStoi(grpName, 1));
					std::string parentLayerRef = entity.contains("parent_layer") ? entity["parent_layer"].template get<std::string>() : "";
					if (parentLayerRef.empty())
					{
						parentLayerRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(d, "parent_layer", "");
					}
					if (!parentLayerRef.empty()) sublayerParentMap[grpName] = parentLayerRef;
					const auto headRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(d, "head", "");
					if (!headRef.empty()) sublayerHeadSpeedChanges.insert(headRef);
					const auto headNoteRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(d, "headNoteHider", "");
					if (!headNoteRef.empty()) sublayerHeadNoteHiders.insert(headNoteRef);
					const auto headConnRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(d, "headConnectorHider", "");
					if (!headConnRef.empty()) sublayerHeadConnectorHiders.insert(headConnRef);
				}
			}
			if (entity.contains("name") && entity.contains("data"))
			{
				std::string eName = entity["name"].template get<std::string>();
				std::string nextRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(entity["data"], "next", "");
				if (!nextRef.empty())
				{
					entityNextMap[eName] = nextRef;
				}
			}
		}

		if (score.layers.empty())
		{
			score.layers.emplace_back(Layer{"", ""});
		}

		// Build hider and speed change layer maps by following next chains
		std::unordered_map<std::string, int> hiderNameToLayerID;
		for (const auto& [layerIdx, headRef] : layerHeadNoteHiders)
		{
			std::string curr = headRef;
			std::unordered_set<std::string> visited;
			while (!curr.empty() && !visited.contains(curr))
			{
				visited.insert(curr);
				hiderNameToLayerID[curr] = layerIdx;
				if (entityNextMap.contains(curr)) curr = entityNextMap[curr];
				else break;
			}
		}
		for (const auto& [layerIdx, headRef] : layerHeadConnectorHiders)
		{
			std::string curr = headRef;
			std::unordered_set<std::string> visited;
			while (!curr.empty() && !visited.contains(curr))
			{
				visited.insert(curr);
				hiderNameToLayerID[curr] = layerIdx;
				if (entityNextMap.contains(curr)) curr = entityNextMap[curr];
				else break;
			}
		}

		std::unordered_map<std::string, int> speedChangeNameToLayerID;
		for (const auto& [layerIdx, headRef] : layerHeadSpeedChanges)
		{
			std::string curr = headRef;
			std::unordered_set<std::string> visited;
			while (!curr.empty() && !visited.contains(curr))
			{
				visited.insert(curr);
				speedChangeNameToLayerID[curr] = layerIdx;
				if (entityNextMap.contains(curr)) curr = entityNextMap[curr];
				else break;
			}
		}

		auto parseSublayerID = [](const std::string& name) -> uint8_t {
			if (name.size() > 1 && name[0] == 's')
			{
				size_t idx = 1;
				while (idx < name.size() && std::isdigit(name[idx])) idx++;
				if (idx > 1)
				{
					try { return static_cast<uint8_t>(std::stoi(name.substr(1, idx - 1))); } catch (...) {}
				}
			}
			return 0;
		};

		auto resolveParentLayerID = [&](const std::string& sublayerKey) -> int {
			if (!sublayerParentMap.contains(sublayerKey)) return 0;
			std::string parentLayer = sublayerParentMap[sublayerKey];
			std::string groupLayerName = (!parentLayer.empty() && parentLayer[0] == 'g') ? parentLayer.substr(1) : parentLayer;
			if (groupLayerName.empty()) return 0;
			std::string mappedLayerName = uniqueLayerNames.contains(groupLayerName) ? uniqueLayerNames[groupLayerName] : groupLayerName;
			const auto layerIter = std::ranges::find(std::as_const(score.layers), mappedLayerName, &Layer::layer_name);
			if (layerIter != score.layers.cend())
			{
				return static_cast<int>(layerIter - score.layers.cbegin());
			}
			const auto directIter = std::ranges::find(std::as_const(score.layers), groupLayerName, &Layer::layer_name);
			if (directIter != score.layers.cend())
			{
				return static_cast<int>(directIter - score.layers.cbegin());
			}
			return 0;
		};

		// Main loop
		for (const auto &entity : entities)
		{
			sEntityArchetype = entity["archetype"].template get<std::string>();

			if (sEntityArchetype == "SimLine" || sEntityArchetype == "TimeScaleGroup")
			{
				// Simultaneous lines and TimeScaleGroups are already handled, ignore in main loop
				continue;
			}

			if (sEntityArchetype != "Initialization" &&
				sEntityArchetype != "Stage" &&
				sEntityArchetype != "#BPM_CHANGE" &&
				sEntityArchetype != "TimeSignature" &&
				sEntityArchetype != "Waypoint")
			{
				sEntityName = entity["name"].template get<std::string>();
			}

			if (sEntityArchetype != "Waypoint")
			{
				jEntityData = entity["data"];
			}

			// Deserialize hit points count
			if (sEntityArchetype == "Initialization")
			{
				score.metadata.life = jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData, "life", std::make_optional(DEFAULT_HITPOINTS_NUMBER));
			}

			// Deserialize time signatures
			if (sEntityArchetype == "TimeSignature")
			{
				const auto measureID = jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData, "measure");
				score.timeSignatures[measureID] =
				{
					measureID,
					jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData, "numerator"),
					jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData, "denominator"),
				};
			}

			// Deserialize tempo changes
			if (sEntityArchetype == "#BPM_CHANGE")
			{
				score.tempoChanges.emplace_back(Tempo
				{
					beatToTick(jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT")),
					jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "#BPM"),
				});
			}

			// Deserialize speed changes and time skips
			if (sEntityArchetype == "TimeScaleChange")
			{
				if (sEntityName.find('e') != std::string::npos)
				{
					// Grouped speed change
					int parsedID = 0;
					try { parsedID = std::stoi(sEntityName.substr(sEntityName.find('e') + 1)); } catch (...) {}
					int tscIndex = nextSpeedChangeID++;
					
					std::string sublayerStr = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "group", "");
					uint8_t sublayer_id = parseSublayerID(sublayerStr);
					if (sublayer_id == 0) sublayer_id = parseSublayerID(sEntityName);
					int targetLayerID = resolveParentLayerID("s" + std::to_string(sublayer_id));

					bool hasLane = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name") && element["name"] == "lane")
						{
							hasLane = true;
							break;
						}
					}
					double beat = jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT", 0.0);
					float defaultLaneVal = (hasLane || std::abs(beat) < 1e-4) ? 0.0f : 5.0f;

					float speedVal = 1.0f;
					bool hasOriginalTimescale = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name") && element["name"] == "original_timescale" && element.contains("value") && element["value"].is_number())
						{
							speedVal = element["value"].get<float>();
							hasOriginalTimescale = true;
							break;
						}
					}
					if (!hasOriginalTimescale)
					{
						speedVal = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "#TIMESCALE", 1.0f);
					}

					bool easeFlag = false;
					bool speedProd = false;
					bool speedAdd = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name"))
						{
							if (element["name"] == "ease" || element["name"] == "interpolation")
							{
								if (element.contains("value"))
								{
									if (element["value"].is_boolean()) easeFlag = element["value"].get<bool>();
									else if (element["value"].is_number()) easeFlag = (element["value"].get<float>() != 0.0f);
									else easeFlag = true;
								}
								else easeFlag = true;
							}
							if (element["name"] == "speed_product")
							{
								speedProd = true;
							}
							if (element["name"] == "speed_addition")
							{
								speedAdd = true;
							}
						}
					}

					int marker = entity.contains("marker") ? entity["marker"].template get<int>() : 0;
					std::string comment = entity.contains("comment") ? entity["comment"].template get<std::string>() : "";

					score.speedChanges[tscIndex] = SpeedChange
					{
						tscIndex,
						beatToTick(beat),
						speedVal,
						targetLayerID,
						sublayer_id,
						2 * jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "lane", defaultLaneVal) + NUM_LANES / 2,
						jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "width", 1.0f),
						easeFlag,
						speedProd,
						speedAdd,
						marker,
						comment
					};
				}
				else if (sEntityName[0] == 't' || std::isdigit(sEntityName[0]))
				{
					// Ungrouped speed change
					int parsedID = 0;
					try { parsedID = std::stoi(sEntityName[0] == 't' ? sEntityName.substr(1) : sEntityName); } catch (...) {}
					int tscIndex = nextSpeedChangeID++;

					bool hasLane = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name") && element["name"] == "lane")
						{
							hasLane = true;
							break;
						}
					}
					double beat = jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT", 0.0);
					float defaultLaneVal = (hasLane || std::abs(beat) < 1e-4) ? 0.0f : 5.0f;

					bool easeFlag = false;
					bool speedProd = false;
					bool speedAdd = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name"))
						{
							if (element["name"] == "ease" || element["name"] == "interpolation")
							{
								if (element.contains("value"))
								{
									if (element["value"].is_boolean()) easeFlag = element["value"].get<bool>();
									else if (element["value"].is_number()) easeFlag = (element["value"].get<float>() != 0.0f);
									else easeFlag = true;
								}
								else easeFlag = true;
							}
							if (element["name"] == "speed_product")
							{
								speedProd = true;
							}
							if (element["name"] == "speed_addition")
							{
								speedAdd = true;
							}
						}
					}

					int marker = entity.contains("marker") ? entity["marker"].template get<int>() : 0;
					std::string comment = entity.contains("comment") ? entity["comment"].template get<std::string>() : "";

					int targetLayerID = currentLayer;
					const auto groupRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "group", "");
					std::string groupLayerName = "";
					if (!groupRef.empty() && groupRef[0] == 'g')
					{
						groupLayerName = groupRef.substr(1);
					}
					else if (!groupRef.empty() && groupRef[0] == 's')
					{
						std::string parentLayer = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "parent_layer", "");
						if (parentLayer.empty() && sublayerParentMap.contains(groupRef))
						{
							parentLayer = sublayerParentMap[groupRef];
						}
						if (!parentLayer.empty() && parentLayer[0] == 'g')
							groupLayerName = parentLayer.substr(1);
						else
							groupLayerName = parentLayer;
					}
					if (!groupLayerName.empty())
					{
						std::string mappedLayerName = groupLayerName;
						if (uniqueLayerNames.contains(groupLayerName))
							mappedLayerName = uniqueLayerNames[groupLayerName];

						const auto layerIter = std::ranges::find(std::as_const(score.layers), mappedLayerName, &Layer::layer_name);
						if (layerIter != score.layers.cend())
						{
							targetLayerID = static_cast<int>(layerIter - score.layers.cbegin());
						}
					}

					// Read speed change entity
					score.speedChanges[tscIndex] = SpeedChange
					{
						tscIndex,
						beatToTick(beat),
						jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "#TIMESCALE", 1.0f),
						targetLayerID,
						0, // sublayer_id
						2 * jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "lane", defaultLaneVal) + NUM_LANES / 2,
						jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "width", 1.0f),
						easeFlag,
						speedProd,
						speedAdd,
						marker,
						comment
					};
				}
				else
				{
					// Unsupported timescale group type or implicit speed change (these have already been deserialized by now via their "t" counterparts)
					continue;
				}
			}
			else if (sEntityArchetype == "TimeSkip")
			{
				int targetLayerID = currentLayer;
				const auto groupRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "group", "");
				std::string groupLayerName = "";
				if (!groupRef.empty() && groupRef[0] == 'g')
				{
					groupLayerName = groupRef.substr(1);
				}
				else if (!groupRef.empty() && groupRef[0] == 's')
				{
					std::string parentLayer = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "parent_layer", "");
					if (!parentLayer.empty() && parentLayer[0] == 'g')
						groupLayerName = parentLayer.substr(1);
					else
						groupLayerName = parentLayer;
				}
				if (!groupLayerName.empty())
				{
					std::string mappedLayerName = groupLayerName;
					if (uniqueLayerNames.contains(groupLayerName))
						mappedLayerName = uniqueLayerNames[groupLayerName];

					const auto layerIter = std::ranges::find(std::as_const(score.layers), mappedLayerName, &Layer::layer_name);
					if (layerIter != score.layers.cend())
					{
						targetLayerID = static_cast<int>(layerIter - score.layers.cbegin());
					}
				}

				// Only load base layer TimeSkips (they start with 't' or a number)
				if (sEntityName[0] == 't' || std::isdigit(sEntityName[0]))
				{
					int tsIndex = nextTimeSkipID++;
					double beat = jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT");
					float skip = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "skip", 1.0f);
					float lane = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "lane", 0.0f);
					float width = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "width", 1.0f);
					int marker = entity.contains("marker") ? entity["marker"].template get<int>() : 0;
					std::string comment = entity.contains("comment") ? entity["comment"].template get<std::string>() : "";
					
					bool speedProd = false;
					bool lateVal = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name"))
						{
							if (element["name"] == "originalSkip" || element["name"] == "speed_product")
							{
								speedProd = true;
							}
							else if (element["name"] == "mode")
							{
								if (element.contains("value") && element["value"].is_number())
									lateVal = (element["value"].get<int>() == 1);
								else if (element.contains("value") && element["value"].is_boolean())
									lateVal = element["value"].get<bool>();
							}
							else if (element["name"] == "late")
							{
								if (element.contains("value") && element["value"].is_boolean())
									lateVal = element["value"].get<bool>();
								else if (element.contains("value") && element["value"].is_number())
									lateVal = (element["value"].get<int>() != 0);
							}
						}
					}
					
					if (speedProd)
					{
						skip = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "originalSkip", skip);
					}

					score.timeSkips[tsIndex] = TimeSkip{
						tsIndex,
						beatToTick(beat),
						skip,
						targetLayerID,
						0, // Base layer TimeSkips have sublayer_id 0
						2.0f * lane + NUM_LANES / 2,
						width,
						speedProd,
						marker,
						comment,
						lateVal
					};
				}
				else if (sEntityName.find('e') != std::string::npos)
				{
					// Explicit Sublayer TimeSkip
					int tsIndex = nextTimeSkipID++;
					const auto sublayer = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "group");
					
					double beat = jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT");
					float skip = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "skip", 1.0f);
					float lane = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "lane", 0.0f);
					float width = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "width", 1.0f);
					int marker = entity.contains("marker") ? entity["marker"].template get<int>() : 0;
					std::string comment = entity.contains("comment") ? entity["comment"].template get<std::string>() : "";
					
					bool speedProd = false;
					bool lateVal = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name"))
						{
							if (element["name"] == "originalSkip" || element["name"] == "speed_product")
							{
								speedProd = true;
							}
							else if (element["name"] == "mode")
							{
								if (element.contains("value") && element["value"].is_number())
									lateVal = (element["value"].get<int>() == 1);
								else if (element.contains("value") && element["value"].is_boolean())
									lateVal = element["value"].get<bool>();
							}
							else if (element["name"] == "late")
							{
								if (element.contains("value") && element["value"].is_boolean())
									lateVal = element["value"].get<bool>();
								else if (element.contains("value") && element["value"].is_number())
									lateVal = (element["value"].get<int>() != 0);
							}
						}
					}
					
					if (speedProd)
					{
						skip = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "originalSkip", skip);
					}

					uint8_t sublayer_id = parseSublayerID(sublayer);
					if (sublayer_id == 0) sublayer_id = parseSublayerID(sEntityName);
					int targetLayerID = resolveParentLayerID("s" + std::to_string(sublayer_id));

					score.timeSkips[tsIndex] = TimeSkip{
						tsIndex,
						beatToTick(beat),
						skip,
						targetLayerID,
						sublayer_id,
						2.0f * lane + NUM_LANES / 2,
						width,
						speedProd,
						marker,
						comment,
						lateVal
					};
				}
			}
			else if (sEntityArchetype == "NoteHider" || sEntityArchetype == "ConnectorHider")
			{
				int targetLayerID = 0;
				if (hiderNameToLayerID.contains(sEntityName))
				{
					targetLayerID = hiderNameToLayerID[sEntityName];
				}
				else
				{
					const auto groupRef = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "group", "");
					std::string groupLayerName = "";
					if (!groupRef.empty() && groupRef[0] == 'g')
					{
						groupLayerName = groupRef.substr(1);
					}
					else if (!groupRef.empty() && groupRef[0] == 's')
					{
						std::string parentLayer = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "parent_layer", "");
						if (parentLayer.empty() && sublayerParentMap.contains(groupRef))
						{
							parentLayer = sublayerParentMap[groupRef];
						}
						if (!parentLayer.empty() && parentLayer[0] == 'g')
							groupLayerName = parentLayer.substr(1);
						else
							groupLayerName = parentLayer;
					}
					if (!groupLayerName.empty())
					{
						std::string mappedLayerName = groupLayerName;
						if (uniqueLayerNames.contains(groupLayerName))
							mappedLayerName = uniqueLayerNames[groupLayerName];

						const auto layerIter = std::ranges::find(std::as_const(score.layers), mappedLayerName, &Layer::layer_name);
						if (layerIter != score.layers.cend())
						{
							targetLayerID = static_cast<int>(layerIter - score.layers.cbegin());
						}
					}
				}

				// Only load base layer Hiders (they start with 'h' or a number)
				if (sEntityName[0] == 'h' || sEntityName.starts_with("nh") || sEntityName.starts_with("ch") || std::isdigit(sEntityName[0]))
				{
					int hIndex = nextHiderID++;
					double beat = jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT");
					float opacityVal = 1.0f;
					if (jsonIO::getIndexOfElemFromSonolusDataArray(jEntityData, "originalOpacity") != -1)
					{
						opacityVal = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "originalOpacity", 1.0f);
					}
					else if (jsonIO::getIndexOfElemFromSonolusDataArray(jEntityData, "opacity") != -1)
					{
						opacityVal = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "opacity", 1.0f);
					}
					else if (jsonIO::getIndexOfElemFromSonolusDataArray(jEntityData, "percentage") != -1)
					{
						opacityVal = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "percentage", 1.0f);
					}

					float lane = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "lane", 0.0f);
					float width = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "width", 1.0f);
					int marker = entity.contains("marker") ? entity["marker"].template get<int>() : 0;
					std::string comment = entity.contains("comment") ? entity["comment"].template get<std::string>() : "";
					
					bool easeFlag = false;
					bool opacityMult = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name"))
						{
							if (element["name"] == "ease" || element["name"] == "interpolation")
							{
								if (element.contains("value"))
								{
									if (element["value"].is_boolean()) easeFlag = element["value"].get<bool>();
									else if (element["value"].is_number()) easeFlag = (element["value"].get<float>() != 0.0f);
									else easeFlag = true;
								}
								else easeFlag = true;
							}
							if (element["name"] == "opacity_multiplication")
							{
								opacityMult = true;
							}
						}
					}
					
					score.hiders[hIndex] = Hider{
						hIndex,
						beatToTick(beat),
						static_cast<int>(std::round(opacityVal * 100.0f)),
						targetLayerID,
						0, // Base layer Hiders have sublayer_id 0
						2.0f * lane + NUM_LANES / 2,
						width,
						easeFlag,
						sEntityArchetype == "ConnectorHider",
						opacityMult,
						marker,
						comment
					};
				}
				else if (sEntityName.size() > 1 && sEntityName[0] == 's')
				{
					// Sublayer Hider
					bool hasOriginalOpacity = (jsonIO::getIndexOfElemFromSonolusDataArray(jEntityData, "originalOpacity") != -1);
					if (!hasOriginalOpacity && sEntityName.find('e') == std::string::npos)
					{
						// Implicit sublayer Hider generated for Sonolus playback -> ignore on import
						continue;
					}

					int hIndex = nextHiderID++;
					const auto sublayer = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "group");
					
					double beat = jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT");
					float opacityVal = 0.0f;
					if (hasOriginalOpacity)
					{
						opacityVal = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "originalOpacity", 0.0f);
					}
					else if (jsonIO::getIndexOfElemFromSonolusDataArray(jEntityData, "opacity") != -1)
					{
						opacityVal = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "opacity", 0.0f);
					}
					else if (jsonIO::getIndexOfElemFromSonolusDataArray(jEntityData, "percentage") != -1)
					{
						opacityVal = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "percentage", 0.0f);
					}

					float lane = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "lane", 0.0f);
					float width = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "width", 1.0f);
					int marker = entity.contains("marker") ? entity["marker"].template get<int>() : 0;
					std::string comment = entity.contains("comment") ? entity["comment"].template get<std::string>() : "";
					
					bool easeFlag = false;
					bool opacityMult = false;
					for (const auto &element : jEntityData)
					{
						if (element.contains("name"))
						{
							if (element["name"] == "ease" || element["name"] == "interpolation")
							{
								if (element.contains("value"))
								{
									if (element["value"].is_boolean()) easeFlag = element["value"].get<bool>();
									else if (element["value"].is_number()) easeFlag = (element["value"].get<float>() != 0.0f);
									else easeFlag = true;
								}
								else easeFlag = true;
							}
							if (element["name"] == "opacity_multiplication")
							{
								opacityMult = true;
							}
						}
					}

					uint8_t sublayer_id = parseSublayerID(sublayer);
					if (sublayer_id == 0) sublayer_id = parseSublayerID(sEntityName);
					int targetLayerID = resolveParentLayerID("s" + std::to_string(sublayer_id));

					score.hiders[hIndex] = Hider{
						hIndex,
						beatToTick(beat),
						static_cast<int>(std::round(opacityVal * 100.0f)),
						targetLayerID,
						sublayer_id,
						2.0f * lane + NUM_LANES / 2,
						width,
						easeFlag,
						sEntityArchetype == "ConnectorHider",
						opacityMult,
						marker,
						comment
					};
				}
			}

			// Deserialize waypoints
			if (sEntityArchetype == "Waypoint")
			{
				score.waypoints.emplace_back(entity);
			}

			// Deserialize notes
			if (sEntityArchetype == "TapNote" ||
				sEntityArchetype == "FlickNote" ||
				sEntityArchetype == "HoldStartNote" ||
				sEntityArchetype == "HoldTickNote" ||
				sEntityArchetype == "IgnoredNote")
			{
					currentNoteIndex = safeStoi(sEntityName, nextNoteID);
					if (currentNoteIndex <= 0) currentNoteIndex = nextNoteID;
					nextNoteID = std::max(nextNoteID, currentNoteIndex + 1);
					holdStepTypes[currentNoteIndex] = HoldStepType::Normal;

					noteType = NoteType::None;
					if (sEntityArchetype == "TapNote")
					{
						noteType = NoteType::Tap;
					}
					
					if (sEntityArchetype == "FlickNote")
					{
						const auto flickDirection = jsonIO::tryGetValueFromSonolusDataArray<uint8_t>(jEntityData, "direction");
						noteType = flickDirection == 0 ? NoteType::FlickLeft :
							flickDirection == 1 ? NoteType::FlickRight :
							flickDirection == 2 ? NoteType::FlickUp :
							NoteType::FlickDown;
					}
					
					if (sEntityArchetype == "HoldStartNote")
					{
						noteType = NoteType::HoldStart;

						// We don't know much at this point about the hold in its entirety, we need to look at the hold connectors, see below
						score.holdNotes[currentNoteIndex] =
						{
							{
								currentNoteIndex,
							}, // The starting hold step i.e. the hold start
						};
					}
					
					if (sEntityArchetype == "HoldTickNote" ||
						sEntityArchetype == "FlickNote")
					{
						skipLane = jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "skip", std::make_optional(std::numeric_limits<float>::infinity()));
						if (skipLane != std::numeric_limits<float>::infinity())
						{
							holdStepTypes[currentNoteIndex] = HoldStepType::Skip;
						}
					}
					
					if (sEntityArchetype == "IgnoredNote") // This is a hidden hold element
					{
						noteType = NoteType::HoldMid;
						holdStepTypes[currentNoteIndex] = HoldStepType::Hidden;
					}

					// Add the note to the score
					// Hold steps are added in a second pass to the holds, see below
					score.notes[currentNoteIndex] = Note
					{
						noteType,
						beatToTick(jsonIO::tryGetValueFromSonolusDataArray<double>(jEntityData, "#BEAT")),
						2 * jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "lane") + NUM_LANES / 2,
						currentNoteIndex,
						jsonIO::tryGetValueFromSonolusDataArray<float>(jEntityData, "width", std::make_optional(1.f)),
					}; // We assume that the note IDs in the file are correct
					const auto noteGroup = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "group", "");
					const uint8_t noteSublayerID = parseSublayerID(noteGroup);
					int noteLayerID = 0;
					if (noteSublayerID > 0)
					{
						noteLayerID = resolveParentLayerID(noteGroup);
					}
					else if (!noteGroup.empty() && noteGroup[0] == 'g')
					{
						std::string noteLayerName = noteGroup.substr(1);
						std::string mappedLayerName = uniqueLayerNames.contains(noteLayerName) ? uniqueLayerNames[noteLayerName] : noteLayerName;
						const auto layerIter = std::ranges::find(std::as_const(score.layers), mappedLayerName, &Layer::layer_name);
						if (layerIter != score.layers.cend()) noteLayerID = static_cast<int>(layerIter - score.layers.cbegin());
					}
					score.notes[currentNoteIndex].layer_id = noteLayerID;
					score.notes[currentNoteIndex].sublayer_id = noteSublayerID;
					score.notes[currentNoteIndex].earlyWindowShortenType = jsonIO::tryGetValueFromSonolusDataArray<ShortenToWindowType>(jEntityData, 
																																		"shortenEarlyWindow", 
																																		std::make_optional(ShortenToWindowType::None));
					score.notes[currentNoteIndex].marker = entity.contains("marker") ? entity["marker"].template get<int>() : 0;
					score.notes[currentNoteIndex].comment = entity.contains("comment") ? entity["comment"].template get<std::string>() : "";
					// Try new key "sfx" first; fall back to legacy key "customSoundEffect" for old files
					{
						const auto sfxVal = jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData,
						                                                                    "sfx",
						                                                                    std::make_optional(-1));
						if (sfxVal >= 0)
						{
							score.notes[currentNoteIndex].customSoundEffect = fromSfxInt(sfxVal);
						}
						else
						{
							// Legacy field name
							score.notes[currentNoteIndex].customSoundEffect =
							    jsonIO::tryGetValueFromSonolusDataArray<CustomSoundEffect>(jEntityData,
								                                                             "customSoundEffect",
								                                                             std::make_optional(CustomSoundEffect::Default));
						}
					}
					
					// Connector SFX
					{
						const auto holdSfxVal = jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData,
						                                                                    "holdSfx",
						                                                                    std::make_optional(-1));
						if (holdSfxVal >= 0)
						{
							score.notes[currentNoteIndex].connectorSfx = fromSfxInt(holdSfxVal);
						}
					}
					// Inverted simline behaviour
					{
						auto invVal = jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData,
						                                                           "invert_simline_behaviour",
						                                                           std::make_optional(-1));
						if (invVal < 0)
						{
							invVal = jsonIO::tryGetValueFromSonolusDataArray<int>(jEntityData,
							                                                      "has_line",
							                                                      std::make_optional(-1));
							if (invVal >= 0)
							{
								score.notes[currentNoteIndex].hasLine = (invVal != 0);
							}
						}
						else
						{
							score.notes[currentNoteIndex].hasLine = (invVal == 0);
						}
					}
					score.notes[currentNoteIndex].sublayer_id = noteSublayerID;
					if (skipLane != std::numeric_limits<float>::infinity())
					{
						score.notes[currentNoteIndex].lane = 2 * skipLane + NUM_LANES / 2;
						skipLane = std::numeric_limits<float>::infinity();
					}
					if (holdStepTypes.contains(currentNoteIndex))
					{
						score.notes[currentNoteIndex].setStepType(holdStepTypes[currentNoteIndex]);
					}
			} // End of note entity handling

			// Collect hold connectors for linking after all entities are parsed
			if (sEntityArchetype == "HoldConnector")
			{
				std::string headStr = jsonIO::tryGetValueFromSonolusDataArray<std::string>(jEntityData, "head", "");
				int headNoteID = safeStoi(headStr, -1);
				if (headNoteID >= 0)
				{
					headToConnector[headNoteID] = jEntityData;
					if (jsonIO::getIndexOfElemFromSonolusDataArray(jEntityData, "prev") == -1)
					{
						holdStartIDs.push_back(headNoteID);
					}
				}
			}
		}

		// Ensure all hold starts identified from connectors without "prev" exist in score.holdNotes
		for (int startID : holdStartIDs)
		{
			HoldStepType startStepType = holdStepTypes.contains(startID) ? holdStepTypes.at(startID) : HoldStepType::Normal;
			if (!score.holdNotes.contains(startID))
			{
				score.holdNotes[startID] = { { startID, startStepType } };
			}
			else
			{
				score.holdNotes[startID].hold_start.step_type = startStepType;
			}
			if (score.notes.contains(startID))
			{
				if (!score.notes[startID].isFlick())
				{
					score.notes[startID].setType(NoteType::HoldStart);
				}
				score.notes[startID].setStepType(startStepType);
			}
		}

		// Reconstruct hold notes from collected connectors
		for (auto& [id, hold] : score.holdNotes)
		{
			int currID = hold.hold_start.ID;
			while (headToConnector.contains(currID))
			{
				const auto& conn = headToConnector.at(currID);
				std::string tailStr = jsonIO::tryGetValueFromSonolusDataArray<std::string>(conn, "tail", "");
				int tailNoteID = safeStoi(tailStr, -1);

				if (score.notes.contains(tailNoteID))
				{
					bool hasNext = jsonIO::getIndexOfElemFromSonolusDataArray(conn, "next") != -1;
					if (hasNext)
					{
						HoldStepType stepType = holdStepTypes.contains(tailNoteID) ? holdStepTypes.at(tailNoteID) : HoldStepType::Normal;
						hold.steps.emplace_back(HoldStep{ tailNoteID, stepType });
						score.notes[tailNoteID].parentID = hold.hold_start.ID;
						if (!score.notes[tailNoteID].isFlick())
						{
							score.notes[tailNoteID].setType(NoteType::HoldMid);
						}
						score.notes[tailNoteID].setStepType(stepType);
						currID = tailNoteID;
					}
					else
					{
						hold.hold_end.ID = tailNoteID;
						score.notes[tailNoteID].parentID = hold.hold_start.ID;
						if (!score.notes[tailNoteID].isFlick())
						{
							score.notes[tailNoteID].setType(NoteType::HoldEnd);
						}

						HoldStepType endStepType = holdStepTypes.contains(tailNoteID) ? holdStepTypes.at(tailNoteID) : HoldStepType::Normal;
						hold.hold_end.step_type = endStepType;
						score.notes[tailNoteID].setStepType(endStepType);
						break;
					}
				}
				else
				{
					break;
				}
			}
		}

		// Shift hold connector sound effects from head notes to tail notes
		for (auto& [id, hold] : score.holdNotes)
		{
			if (score.notes.find(hold.hold_start.ID) == score.notes.end() ||
				score.notes.find(hold.hold_end.ID) == score.notes.end())
			{
				continue;
			}

			hold.sortHoldSteps(score);

			std::vector<int> noteIDs;
			noteIDs.push_back(hold.hold_start.ID);
			for (const auto& step : hold.steps)
			{
				noteIDs.push_back(step.ID);
			}
			noteIDs.push_back(hold.hold_end.ID);

			for (size_t i = noteIDs.size() - 1; i > 0; --i)
			{
				score.notes[noteIDs[i]].connectorSfx = score.notes[noteIDs[i - 1]].connectorSfx;
			}

			score.notes[hold.hold_start.ID].connectorSfx = CustomSoundEffect::Default;
		}

		// Sanitize and purge nonsensical / incomplete hold and note objects
		std::vector<int> invalidHoldIDs;
		for (const auto& [id, hold] : score.holdNotes)
		{
			if (!score.notes.contains(hold.hold_start.ID) ||
				!score.notes.contains(hold.hold_end.ID) ||
				hold.hold_start.ID == hold.hold_end.ID)
			{
				invalidHoldIDs.push_back(id);
			}
		}
		for (int hid : invalidHoldIDs)
		{
			score.holdNotes.erase(hid);
		}

		// Clean up steps within valid holds that don't exist in score.notes
		for (auto& [id, hold] : score.holdNotes)
		{
			std::erase_if(hold.steps, [&](const HoldStep& step) {
				return !score.notes.contains(step.ID);
			});
		}

		// Clean up notes that reference non-existent holds or are orphaned hold parts (e.g. disconnected IgnoredNotes)
		std::vector<int> orphanNoteIDs;
		for (auto& [nid, n] : score.notes)
		{
			if (n.getType() == NoteType::HoldMid || n.getType() == NoteType::HoldEnd)
			{
				if (n.parentID == -1 || !score.holdNotes.contains(n.parentID))
				{
					// Disconnected hold mid/end (such as standalone IgnoredNotes) - delete them
					orphanNoteIDs.push_back(nid);
				}
			}
			else if (n.getType() == NoteType::HoldStart)
			{
				if (!score.holdNotes.contains(nid))
				{
					// Convert orphaned hold start to tap (or remove if hidden)
					if (n.getStepType() == HoldStepType::Hidden)
					{
						orphanNoteIDs.push_back(nid);
					}
					else
					{
						n.setType(NoteType::Tap);
						n.setStepType(HoldStepType::Normal);
						n.parentID = -1;
					}
				}
			}
			else if (n.parentID != -1 && !score.holdNotes.contains(n.parentID))
			{
				n.parentID = -1;
			}
		}

		for (int oid : orphanNoteIDs)
		{
			score.notes.erase(oid);
		}

		int maxNID = 0;
		for (auto it = score.notes.begin(); it != score.notes.end(); ++it)
		{
			if (it->first > maxNID)
				maxNID = it->first;
		}
		nextNoteID = maxNID + 1;

		int maxSCID = 0;
		for (auto it = score.speedChanges.begin(); it != score.speedChanges.end(); ++it)
		{
			if (it->first > maxSCID)
				maxSCID = it->first;
		}
		nextSpeedChangeID = maxSCID + 1;

		int maxTSID = 0;
		for (auto it = score.timeSkips.begin(); it != score.timeSkips.end(); ++it)
		{
			if (it->first > maxTSID)
				maxTSID = it->first;
		}
		nextTimeSkipID = maxTSID + 1;

		for (const auto& [_, n] : score.notes)
		{
			if (n.sublayer_id > 0)
			{
				if (std::find(score.sublayers.begin(), score.sublayers.end(), n.sublayer_id) == score.sublayers.end())
					score.sublayers.push_back(n.sublayer_id);
			}
		}
		for (const auto& [_, sc] : score.speedChanges)
		{
			if (sc.sublayer_id > 0)
			{
				if (std::find(score.sublayers.begin(), score.sublayers.end(), sc.sublayer_id) == score.sublayers.end())
					score.sublayers.push_back(sc.sublayer_id);
			}
		}
		for (const auto& [_, ts] : score.timeSkips)
		{
			if (ts.sublayer_id > 0)
			{
				if (std::find(score.sublayers.begin(), score.sublayers.end(), ts.sublayer_id) == score.sublayers.end())
					score.sublayers.push_back(ts.sublayer_id);
			}
		}
		for (const auto& [_, h] : score.hiders)
		{
			if (h.sublayer_id > 0)
			{
				if (std::find(score.sublayers.begin(), score.sublayers.end(), h.sublayer_id) == score.sublayers.end())
					score.sublayers.push_back(h.sublayer_id);
			}
		}

		std::ranges::sort(score.sublayers);
		auto [sLast, sEnd] = std::ranges::unique(score.sublayers);
		score.sublayers.erase(sLast, sEnd);

		uint8_t maxSublayerID = 0;
		for (size_t i = 0; i < score.sublayers.size(); ++i)
		{
			if (score.sublayers[i] > maxSublayerID)
				maxSublayerID = score.sublayers[i];
		}
		score.nextSublayerID = maxSublayerID + 1;

		std::ranges::sort(score.waypoints, {}, &Waypoint::tick);

		score.metadata.musicOffset = saveFileRoot.contains("bgmOffset") ? - saveFileRoot["bgmOffset"].template get<float>() * 1'000 : 0.0f;

		// The code simply assumes that the list of time signatures is never empty,
		// which is true for scores created with this application, but not for scores
		// created with Sonolus, fixing it in the simplest possible way.
		if (score.timeSignatures.empty())
		{
			score.timeSignatures[0] = {0, 4, 4};
		}

		// The code simply assumes that the list of layers is never empty,
		// which is true for scores created with this application, but not for scores
		// created with Sonolus, fixing it in the simplest possible way.
		if (score.layers.empty())
		{
			score.layers.emplace_back(Layer{"default"});
		}

		return score;
	}

	void serializeScore(const Score& score, const std::string& filename)
	{
		std::vector<nlohmann::json> entities = nlohmann::json::array();
		std::unordered_set<int> serializedTimeSkipIDs;

		// This will store the data for each entity no matter its archetype
		// It needs to be emptied after each stage so that it can be reused
		std::vector<nlohmann::json> entityData = nlohmann::json::array();

		entityData.push_back({{"name", "life"},
							  {"value", score.metadata.life},
							 });
		entityData.push_back({{"name", "scoreSystem"},
							  {"value", 1},
							 });

		entities.push_back({{"archetype", "Initialization"},
							{"data", entityData},
						   });

		entityData.clear();

		entities.push_back(R"(
        {
            "archetype": "Stage",
            "data": []
        }
		)"_json);

		// Serialize time signatures
		for (const auto &[id, timeSignature] : score.timeSignatures)
		{
			entityData.push_back({{"name", "measure"},
								  {"value", timeSignature.measure}, // These are the numbered ticks on the timeline - the only valid place to add time signatures
								 });
			entityData.push_back({{"name", "numerator"},
								  {"value", timeSignature.numerator},
								 });
			entityData.push_back({{"name", "denominator"},
								  {"value", timeSignature.denominator},
								 });
			entities.push_back({{"archetype", "TimeSignature"},
								{"data", entityData},
							   });
			entityData.clear();
		}

		// Serialize tempo changes
		for (const auto &tempoChange : score.tempoChanges)
		{
			entityData.push_back({{"name", "#BEAT"},
							      {"value", tickToBeat(tempoChange.tick)},
								 });
			entityData.push_back({{"name", "#BPM"},
								  {"value", tempoChange.bpm},
								 });
			entities.push_back({{"archetype", "#BPM_CHANGE"},
							    {"data", entityData},
							   });
			entityData.clear();
		}

		// Serialize layers, sublayers and speed changes
		int namingIndex = 0;
		std::map<int, std::string> layerHeadSpeedName;
		for (const auto &layer : score.layers)
		{
			const auto layerID = &layer - &score.layers[0];

			// Extract the layer's ungrouped speed changes and time skips into a combined list
			struct CombinedLayerItem
			{
				std::string name;
				int tick{0};
				float lane{0.0f};
				bool isTimeSkip{false};
				SpeedChange speedChange{};
				TimeSkip timeSkip{};
			};

			std::vector<CombinedLayerItem> combinedLayerItems;

			// We need ungroupedLayerSpeedChanges for sublayer serialization interpolation against the base layer
			std::vector<decltype(score.speedChanges)::mapped_type> ungroupedLayerSpeedChanges;
			std::ranges::for_each(std::as_const(score.speedChanges), [&ungroupedLayerSpeedChanges, layerID](const auto &elem)
			{
				if (elem.second.layer_id == layerID && !elem.second.sublayer_id)
				{
					ungroupedLayerSpeedChanges.push_back(elem.second);
				}
			});

			auto speedChangeCompare = [](const SpeedChange& a, const SpeedChange& b) {
				if (a.tick != b.tick) return a.tick < b.tick;
				return a.lane < b.lane;
			};

			// Sort the layer's ungrouped speed changes ascendingly by tick and then lane
			std::ranges::sort(ungroupedLayerSpeedChanges, speedChangeCompare);

			std::ranges::for_each(std::as_const(score.speedChanges), [&combinedLayerItems, layerID](const auto &elem)
			{
				if (elem.second.layer_id == layerID && !elem.second.sublayer_id)
				{
					CombinedLayerItem item;
					item.name = "t" + std::to_string(elem.second.ID);
					item.tick = elem.second.tick;
					item.lane = elem.second.lane;
					item.isTimeSkip = false;
					item.speedChange = elem.second;
					combinedLayerItems.push_back(item);
				}
			});

			std::ranges::for_each(std::as_const(score.timeSkips), [&combinedLayerItems, layerID, &serializedTimeSkipIDs](const auto &elem)
			{
				if (elem.second.layer_id == layerID && !elem.second.sublayer_id)
				{
					CombinedLayerItem item;
					item.name = std::to_string(elem.second.ID);
					item.tick = elem.second.tick;
					item.lane = elem.second.lane;
					item.isTimeSkip = true;
					item.timeSkip = elem.second;
					combinedLayerItems.push_back(item);
					
					// Mark as serialized so it doesn't fall through to the standalone loop
					serializedTimeSkipIDs.insert(elem.second.ID);
				}
			});

			// Sort combined items chronologically by tick, then by lane, then by type
			std::ranges::sort(combinedLayerItems, [](const CombinedLayerItem &a, const CombinedLayerItem &b) {
				if (a.tick != b.tick) return a.tick < b.tick;
				if (a.lane != b.lane) return a.lane < b.lane;
				return a.isTimeSkip < b.isTimeSkip;
			});

			// Assign a unified naming index to avoid collisions between SpeedChanges and TimeSkips
			for (auto &item : combinedLayerItems)
			{
				item.name = "t" + std::to_string(namingIndex++);
			}

			if (!combinedLayerItems.empty())
			{
				entityData.push_back({{"name", "head"}, {"ref", combinedLayerItems[0].name}});
				for (const auto &clItem : combinedLayerItems)
				{
					if (!clItem.isTimeSkip)
					{
						layerHeadSpeedName[layerID] = clItem.name;
						break;
					}
				}
			}
			if (layer.note_speed.size())
			{
				entityData.push_back({{"name", "noteSpeed"},
									  {"value", std::stof(layer.note_speed)},
									 });
			}
			entities.push_back({{"name", "g" + layer.layer_name},
								{"archetype", "TimeScaleGroup"},
								{"data", entityData},
							   });
			entityData.clear();

			// Serialize each item in the layer's ungrouped combined chain
			for (size_t i = 0; i < combinedLayerItems.size(); ++i)
			{
				const auto &item = combinedLayerItems[i];
				std::string nextRef = (i + 1 < combinedLayerItems.size()) ? combinedLayerItems[i + 1].name : "";

				if (!item.isTimeSkip)
				{
					const auto &ungroupedSpeedChange = item.speedChange;
					entityData.push_back({{"name", "group"},
										  {"ref", "g" + layer.layer_name},
										 });
					entityData.push_back({{"name", "#BEAT"},
										  {"value", tickToBeat(ungroupedSpeedChange.tick)},
										 });
					entityData.push_back({{"name", "lane"}, {"value", (ungroupedSpeedChange.lane - NUM_LANES / 2) / 2.0f}});
					entityData.push_back({{"name", "#TIMESCALE"},
										  {"value", roundFloat(ungroupedSpeedChange.speed)},
										 });
					if (ungroupedSpeedChange.width != 1.0f)
						entityData.push_back({{"name", "width"}, {"value", ungroupedSpeedChange.width}});
					if (ungroupedSpeedChange.interpolation)
						entityData.push_back({{"name", "ease"}, {"value", 1.0f}});
					if (ungroupedSpeedChange.speedAddition)
						entityData.push_back({{"name", "speed_addition"}, {"value", 1.0f}});

					if (!nextRef.empty())
					{
						entityData.push_back({{"name", "next"},
											  {"ref", nextRef},
											 });
					}

					nlohmann::json entity;
					entity["name"] = item.name;
					entity["archetype"] = "TimeScaleChange";
					if (ungroupedSpeedChange.marker > 0)
					{
						entity["marker"] = ungroupedSpeedChange.marker;
						entity["comment"] = ungroupedSpeedChange.comment;
					}
					entity["data"] = entityData;
					entities.push_back(entity);
					entityData.clear();
				}
				else
				{
					const auto &ts = item.timeSkip;
					entityData.push_back({{"name", "group"},
										  {"ref", "g" + layer.layer_name},
										 });
					entityData.push_back({{"name", "#BEAT"},
										  {"value", tickToBeat(ts.tick)},
										 });
					entityData.push_back({{"name", "lane"},
										  {"value", (ts.lane - NUM_LANES / 2) / 2.0f},
										 });
					
					// For ungrouped TimeSkips, the current speed is evaluated against ungrouped speed changes only
					float currentSpeed = 1.0f;
					if (ts.speedProduct)
					{
						const SpeedChange *curr = nullptr;
						const SpeedChange *next = nullptr;
						for (size_t k = 0; k < combinedLayerItems.size(); ++k)
						{
							if (!combinedLayerItems[k].isTimeSkip && combinedLayerItems[k].speedChange.tick <= ts.tick)
							{
								curr = &combinedLayerItems[k].speedChange;
								
								// Find next speed change
								next = nullptr;
								for (size_t l = k + 1; l < combinedLayerItems.size(); ++l)
								{
									if (!combinedLayerItems[l].isTimeSkip)
									{
										next = &combinedLayerItems[l].speedChange;
										break;
									}
								}
							}
						}
						
						if (!curr)
						{
							// Find first speed change
							for (const auto &clItem : combinedLayerItems)
							{
								if (!clItem.isTimeSkip)
								{
									currentSpeed = clItem.speedChange.speed;
									break;
								}
							}
						}
						else if (curr->interpolation && next)
						{
							float ratio = (float)(ts.tick - curr->tick) / (float)(next->tick - curr->tick);
							currentSpeed = std::lerp(curr->speed, next->speed, ratio);
						}
						else
						{
							currentSpeed = curr->speed;
						}
					}

					entityData.push_back({{"name", "skip"},
										  {"value", roundFloat(ts.speedProduct ? (ts.skip * currentSpeed) : ts.skip)},
										 });

					if (ts.speedProduct)
					{
						entityData.push_back({{"name", "originalSkip"},
											  {"value", roundFloat(ts.skip)},
											 });
					}

					if (ts.late)
					{
						entityData.push_back({{"name", "mode"},
											  {"value", 1},
											 });
					}

					if (!nextRef.empty())
					{
						entityData.push_back({{"name", "next"},
											  {"ref", nextRef},
											 });
					}

					// Find preceding TimeScaleChange for TimeSkip (omit if none precedes it so it never points at itself)
					std::string prevTSC;
					for (int j = static_cast<int>(i) - 1; j >= 0; --j)
					{
						if (!combinedLayerItems[j].isTimeSkip)
						{
							prevTSC = combinedLayerItems[j].name;
							break;
						}
					}

					// Find subsequent TimeScaleChange for TimeSkip
					std::string nextTSC;
					for (size_t j = i + 1; j < combinedLayerItems.size(); ++j)
					{
						if (!combinedLayerItems[j].isTimeSkip)
						{
							nextTSC = combinedLayerItems[j].name;
							break;
						}
					}

					if (!prevTSC.empty())
					{
						entityData.push_back({{"name", "prevTimeScaleChange"},
											  {"ref", prevTSC},
											 });
					}

					if (!nextTSC.empty())
					{
						entityData.push_back({{"name", "nextTimeScaleChange"},
											  {"ref", nextTSC},
											 });
					}

					nlohmann::json entity;
					entity["name"] = item.name;
					entity["archetype"] = "TimeSkip";
					if (ts.marker > 0)
					{
						entity["marker"] = ts.marker;
						entity["comment"] = ts.comment;
					}
					entity["data"] = entityData;
					entities.push_back(entity);
					entityData.clear();
				}
			} // End of loop over the combined layer items

			// Serialize the layer's sublayers
			for (const auto sublayerID : std::as_const(score.sublayers))
			{
				int subParent = -1;
				for (const auto& [id, n] : score.notes) if (n.sublayer_id == sublayerID) { subParent = n.layer_id; break; }
				if (subParent == -1) {
					for (const auto& [id, sc] : score.speedChanges) if (sc.sublayer_id == sublayerID) { subParent = sc.layer_id; break; }
				}
				if (subParent == -1) {
					for (const auto& [id, ts] : score.timeSkips) if (ts.sublayer_id == sublayerID) { subParent = ts.layer_id; break; }
				}
				if (subParent == -1) {
					for (const auto& [id, h] : score.hiders) if (h.sublayer_id == sublayerID) { subParent = h.layer_id; break; }
				}

				if (subParent != layerID)
				{
					// This sublayer belongs to a different layer or has no entities
					continue;
				}

				// Extract the sublayer's speed changes into a vector because that's sortable
				std::vector<decltype(score.speedChanges)::mapped_type> sublayerSpeedChanges;
				std::ranges::for_each(score.speedChanges, [&sublayerSpeedChanges, sublayerID](const auto &speedChange)
				{
					if (speedChange.second.sublayer_id == sublayerID)
					{
						sublayerSpeedChanges.push_back(speedChange.second);
					}
				});

				// Sort the sublayer's speed changes ascendingly by tick and then lane
				std::ranges::sort(sublayerSpeedChanges, speedChangeCompare);

				// Build parentScs (parent layer speed changes), sublayerMultScs (multiplicative), and sublayerAddScs (additive)
				std::vector<SpeedChange> parentScs = ungroupedLayerSpeedChanges;
				std::vector<SpeedChange> sublayerMultScs;
				std::vector<SpeedChange> sublayerAddScs;

				for (const auto& sc : sublayerSpeedChanges)
				{
					if (sc.speedAddition)
						sublayerAddScs.push_back(sc);
					else
						sublayerMultScs.push_back(sc);
				}

				// Ensure parentScs has an entry at tick 0 (inheriting firstmost parent speed change if available, without ease)
				if (parentScs.empty())
				{
					SpeedChange pc0{};
					pc0.ID = -1;
					pc0.tick = 0;
					pc0.speed = 1.0f;
					pc0.sublayer_id = 0;
					pc0.layer_id = layerID;
					pc0.interpolation = false;
					parentScs.insert(parentScs.begin(), pc0);
				}
				else if (parentScs.front().tick > 0)
				{
					SpeedChange pc0 = parentScs.front();
					pc0.ID = -1;
					pc0.tick = 0;
					pc0.interpolation = false;
					parentScs.insert(parentScs.begin(), pc0);
				}

				// Ensure sublayerMultScs has an entry at tick 0 (default 1.0)
				if (sublayerMultScs.empty() || sublayerMultScs.front().tick > 0)
				{
					SpeedChange sc0{};
					sc0.ID = -1;
					sc0.tick = 0;
					sc0.speed = 1.0f;
					sc0.sublayer_id = sublayerID;
					sc0.layer_id = layerID;
					sc0.interpolation = false;
					sc0.speedAddition = false;
					sublayerMultScs.insert(sublayerMultScs.begin(), sc0);
				}

				// Ensure sublayerAddScs has an entry at tick 0 (default 0.0)
				if (sublayerAddScs.empty() || sublayerAddScs.front().tick > 0)
				{
					SpeedChange sc0{};
					sc0.ID = -1;
					sc0.tick = 0;
					sc0.speed = 0.0f;
					sc0.sublayer_id = sublayerID;
					sc0.layer_id = layerID;
					sc0.interpolation = false;
					sc0.speedAddition = true;
					sublayerAddScs.insert(sublayerAddScs.begin(), sc0);
				}

				// Collect all unique breakpoints
				std::vector<int> breakpoints;
				for (const auto& sc : parentScs)
					breakpoints.push_back(sc.tick);
				for (const auto& sc : sublayerMultScs)
					breakpoints.push_back(sc.tick);
				for (const auto& sc : sublayerAddScs)
					breakpoints.push_back(sc.tick);

				std::ranges::sort(breakpoints);
				auto [last, end] = std::ranges::unique(breakpoints);
				breakpoints.erase(last, end);

				// Generate final timescale changes
				std::vector<SerializedSpeedChange> emitted;
				const int APPROXIMATION_STEP = std::max(1, config.doubleInterpolationDensity);

				// 1. Process intervals for subdivision (Case D)
				for (size_t j = 0; j + 1 < breakpoints.size(); ++j)
				{
					int tStart = breakpoints[j];
					int tEnd = breakpoints[j + 1];

					// Find active speed change in parent
					auto pIt = std::upper_bound(parentScs.begin(), parentScs.end(), tStart,
						[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
					auto activeP = std::prev(pIt);
					bool parentInterpolates = activeP->interpolation && (pIt != parentScs.end());

					// Find active speed change in sublayer multiplicative
					auto smIt = std::upper_bound(sublayerMultScs.begin(), sublayerMultScs.end(), tStart,
						[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
					auto activeSm = std::prev(smIt);
					bool sublayerMultInterpolates = activeSm->interpolation && (smIt != sublayerMultScs.end());

					if (parentInterpolates && sublayerMultInterpolates)
					{
						// Case D: linear * linear (quadratic) -> subdivide intermediate points
						// We emit intermediate points strictly inside (tStart, tEnd)
						for (int t = tStart + APPROXIMATION_STEP; t < tEnd; t += APPROXIMATION_STEP)
						{
							float pSpeed = getSpeedLimit(parentScs, t, false, 1.0f);
							float smSpeed = getSpeedLimit(sublayerMultScs, t, false, 1.0f);
							float saSpeed = getSpeedLimit(sublayerAddScs, t, false, 0.0f);
							SerializedSpeedChange ssc{};
							ssc.tick = t;
							ssc.speed = pSpeed * smSpeed + saSpeed;
							ssc.interpolation = true;
							ssc.lane = 0.0f;
							ssc.isExplicit = false;
							emitted.push_back(ssc);
						}
					}
				}

				// 2. Process breakpoints (including discontinuity, explicit, and implicit logic)
				for (int b : breakpoints)
				{
					float parentLeft = getSpeedLimit(parentScs, b, true, 1.0f);
					float parentRight = getSpeedLimit(parentScs, b, false, 1.0f);
					float sublayerMultLeft = getSpeedLimit(sublayerMultScs, b, true, 1.0f);
					float sublayerMultRight = getSpeedLimit(sublayerMultScs, b, false, 1.0f);
					float sublayerAddLeft = getSpeedLimit(sublayerAddScs, b, true, 0.0f);
					float sublayerAddRight = getSpeedLimit(sublayerAddScs, b, false, 0.0f);

					float leftProduct = parentLeft * sublayerMultLeft + sublayerAddLeft;
					float rightProduct = parentRight * sublayerMultRight + sublayerAddRight;

					// Find active next segment properties starting at b
					auto pIt = std::upper_bound(parentScs.begin(), parentScs.end(), b,
						[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
					auto activeP = std::prev(pIt);
					bool parentInterpolates = activeP->interpolation && (pIt != parentScs.end());

					auto smIt = std::upper_bound(sublayerMultScs.begin(), sublayerMultScs.end(), b,
						[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
					auto activeSm = std::prev(smIt);
					bool sublayerMultInterpolates = activeSm->interpolation && (smIt != sublayerMultScs.end());

					auto saIt = std::upper_bound(sublayerAddScs.begin(), sublayerAddScs.end(), b,
						[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
					auto activeSa = std::prev(saIt);
					bool sublayerAddInterpolates = activeSa->interpolation && (saIt != sublayerAddScs.end());

					bool nextSegmentInterpolates = parentInterpolates || sublayerMultInterpolates || sublayerAddInterpolates;

					// Check if there is an explicit sublayer speed change at tick b
					auto sublayerScIt = std::ranges::find_if(sublayerSpeedChanges, [b](const SpeedChange& sc) {
						return sc.tick == b;
					});
					bool hasExplicit = (sublayerScIt != sublayerSpeedChanges.end());

					// A discontinuity (instant jump) exists if the left limit differs from the right limit
					bool isDiscontinuous = (leftProduct != rightProduct);

					// Calculate if the previous segment interpolated
					bool prevSegmentInterpolates = false;
					if (b > breakpoints.front())
					{
						auto bIt = std::ranges::find(breakpoints, b);
						int tStart = *std::prev(bIt);

						auto activeP_prev = std::prev(std::upper_bound(parentScs.begin(), parentScs.end(), tStart,
							[](int tick, const SpeedChange& sc) { return tick < sc.tick; }));
						auto pIt_prev = std::upper_bound(parentScs.begin(), parentScs.end(), tStart,
							[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
						bool parentInterpolates_prev = activeP_prev->interpolation && (pIt_prev != parentScs.end());

						auto activeSm_prev = std::prev(std::upper_bound(sublayerMultScs.begin(), sublayerMultScs.end(), tStart,
							[](int tick, const SpeedChange& sc) { return tick < sc.tick; }));
						auto smIt_prev = std::upper_bound(sublayerMultScs.begin(), sublayerMultScs.end(), tStart,
							[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
						bool sublayerMultInterpolates_prev = activeSm_prev->interpolation && (smIt_prev != sublayerMultScs.end());

						auto activeSa_prev = std::prev(std::upper_bound(sublayerAddScs.begin(), sublayerAddScs.end(), tStart,
							[](int tick, const SpeedChange& sc) { return tick < sc.tick; }));
						auto saIt_prev = std::upper_bound(sublayerAddScs.begin(), sublayerAddScs.end(), tStart,
							[](int tick, const SpeedChange& sc) { return tick < sc.tick; });
						bool sublayerAddInterpolates_prev = activeSa_prev->interpolation && (saIt_prev != sublayerAddScs.end());

						prevSegmentInterpolates = parentInterpolates_prev || sublayerMultInterpolates_prev || sublayerAddInterpolates_prev;
					}

					// Emit implicit_pre (target of previous segment) if discontinuous and previous segment interpolated
					if (isDiscontinuous && prevSegmentInterpolates)
					{
						SerializedSpeedChange sscPre{};
						sscPre.tick = b;
						sscPre.speed = leftProduct;
						sscPre.interpolation = false;
						sscPre.lane = -1000.0f; // Sorts before explicit
						sscPre.isExplicit = false;
						emitted.push_back(sscPre);
					}

					// Emit explicit or implicit right limit at b
					if (hasExplicit)
					{
						for (const auto& sc : sublayerSpeedChanges)
						{
							if (sc.tick == b)
							{
								SerializedSpeedChange sscExpl{};
								sscExpl.tick = b;
								sscExpl.speed = rightProduct;
								sscExpl.interpolation = sc.interpolation;
								sscExpl.lane = sc.lane;
								sscExpl.isExplicit = true;
								sscExpl.originalID = sc.ID;
								sscExpl.width = sc.width;
								sscExpl.originalTimescale = sc.speed;
								sscExpl.speedProduct = sc.speedProduct;
								sscExpl.speedAddition = sc.speedAddition;
								sscExpl.marker = sc.marker;
								sscExpl.comment = sc.comment;
								emitted.push_back(sscExpl);
							}
						}

						auto lastExplicitIt = std::find_if(sublayerSpeedChanges.rbegin(), sublayerSpeedChanges.rend(), [b](const SpeedChange& sc) {
							return sc.tick == b;
						});

						// If the last explicit change does not interpolate but the next segment does,
						// emit implicit_post to continue linear interpolation in the exported JSON
						if (lastExplicitIt != sublayerSpeedChanges.rend() && !lastExplicitIt->interpolation && nextSegmentInterpolates)
						{
							SerializedSpeedChange sscPost{};
							sscPost.tick = b;
							sscPost.speed = rightProduct;
							sscPost.interpolation = true;
							sscPost.lane = 1000.0f; // Sorts after explicit
							sscPost.isExplicit = false;
							emitted.push_back(sscPost);
						}
					}
					else
					{
						SerializedSpeedChange sscImpl{};
						sscImpl.tick = b;
						sscImpl.speed = rightProduct;
						// If this is the last breakpoint, it terminates the sequence and does not interpolate
						sscImpl.interpolation = (b == breakpoints.back()) ? false : nextSegmentInterpolates;
						sscImpl.lane = 0.0f;
						sscImpl.isExplicit = false;
						emitted.push_back(sscImpl);
					}
				}

				// Sort all emitted changes by tick, then by lane
				auto emittedCompare = [](const SerializedSpeedChange& a, const SerializedSpeedChange& b) {
					if (a.tick != b.tick) return a.tick < b.tick;
					return a.lane < b.lane;
				};
				std::ranges::sort(emitted, emittedCompare);

				// Names will be assigned after combining and sorting with TimeSkips

				// Collect all TimeSkips for this sublayer group, including parent layer TimeSkips
				std::vector<TimeSkip> sublayerTimeSkips;
				for (const auto &[id, ts] : score.timeSkips)
				{
					if (ts.sublayer_id == sublayerID || (ts.layer_id == layerID && ts.sublayer_id == 0))
					{
						sublayerTimeSkips.push_back(ts);
						if (ts.sublayer_id == sublayerID)
							serializedTimeSkipIDs.insert(ts.ID);
					}
				}

				struct CombinedTimescaleItem
				{
					std::string name;
					int tick{0};
					float lane{0.0f};
					bool isTimeSkip{false};
					size_t emittedIndex{0};
					TimeSkip timeSkip{};
				};

				std::vector<CombinedTimescaleItem> combinedItems;
				for (size_t i = 0; i < emitted.size(); ++i)
				{
					CombinedTimescaleItem item;
					item.tick = emitted[i].tick;
					item.lane = emitted[i].lane;
					item.isTimeSkip = false;
					item.emittedIndex = i;
					combinedItems.push_back(item);
				}

				for (const auto &ts : sublayerTimeSkips)
				{
					CombinedTimescaleItem item;
					item.tick = ts.tick;
					item.lane = (ts.lane - NUM_LANES / 2) / 2.0f;
					item.isTimeSkip = true;
					item.timeSkip = ts;
					combinedItems.push_back(item);
				}

				// Sort combined items chronologically by tick, then by lane, then by type
				std::ranges::sort(combinedItems, [](const CombinedTimescaleItem &a, const CombinedTimescaleItem &b) {
					if (a.tick != b.tick) return a.tick < b.tick;
					if (a.lane != b.lane) return a.lane < b.lane;
					return a.isTimeSkip < b.isTimeSkip;
				});

				// Assign unified naming index for 'e' (explicit) and 'i' (implicit)
				int sublayerNamingIndex = 0;
				for (auto &item : combinedItems)
				{
					bool isExplicit = false;
					if (item.isTimeSkip)
					{
						isExplicit = (item.timeSkip.sublayer_id == sublayerID);
					}
					else
					{
						isExplicit = emitted[item.emittedIndex].isExplicit;
					}
					item.name = "s" + std::to_string(sublayerID) + (isExplicit ? "e" : "i") + std::to_string(sublayerNamingIndex++);
					
					// Also update the emitted array so the TimeScaleChange serialization uses the correct name
					if (!item.isTimeSkip)
					{
						emitted[item.emittedIndex].name = item.name;
					}
				}

				// Serialize the sublayer group head
				if (!combinedItems.empty())
				{
					entityData.push_back({{"name", "head"},
										  {"ref", combinedItems[0].name},
										 });
				}

				// Only serialize the notes' speed if it's set on the parent layer
				if (layer.note_speed.size())
				{
					entityData.push_back({{"name", "noteSpeed"},
										  {"value", std::stof(layer.note_speed)},
										 });
				}

				entities.push_back({{"name", "s" + std::to_string(sublayerID)},
									{"parent_layer", "g" + layer.layer_name},
									{"archetype", "TimeScaleGroup"},
									{"data", entityData}
									});
				entityData.clear();

				// Serialize each item in the combined timescale chain
				for (size_t i = 0; i < combinedItems.size(); ++i)
				{
					const auto &item = combinedItems[i];
					std::string nextRef = (i + 1 < combinedItems.size()) ? combinedItems[i + 1].name : "";

					if (!item.isTimeSkip)
					{
						const auto &ssc = emitted[item.emittedIndex];
						entityData.push_back({{"name", "group"},
											  {"ref", "s" + std::to_string(sublayerID)},
											 });
						entityData.push_back({{"name", "#BEAT"},
											  {"value", tickToBeat(ssc.tick)},
											 });
						entityData.push_back({{"name", "#TIMESCALE"},
											  {"value", roundFloat(ssc.speed)},
											 });

						if (ssc.isExplicit)
						{
							entityData.push_back({{"name", "original_timescale"},
												  {"value", roundFloat(ssc.originalTimescale)},
												 });
							entityData.push_back({{"name", "lane"}, {"value", (ssc.lane - NUM_LANES / 2) / 2.0f}});
							if (ssc.width != 1.0f)
								entityData.push_back({{"name", "width"}, {"value", ssc.width}});
							if (ssc.speedAddition)
								entityData.push_back({{"name", "speed_addition"}, {"value", 1.0f}});
						}

						if (ssc.interpolation)
						{
							entityData.push_back({{"name", "ease"}, {"value", 1.0f}});
						}

						if (!nextRef.empty())
						{
							entityData.push_back({{"name", "next"},
												  {"ref", nextRef},
												 });
						}

						nlohmann::json entity;
						entity["name"] = ssc.name;
						entity["archetype"] = "TimeScaleChange";
						if (ssc.marker > 0)
						{
							entity["marker"] = ssc.marker;
							entity["comment"] = ssc.comment;
						}
						entity["data"] = entityData;
						entities.push_back(entity);
						entityData.clear();
					}
					else
					{
						const auto &ts = item.timeSkip;
						entityData.push_back({{"name", "group"},
											  {"ref", "s" + std::to_string(sublayerID)},
											 });
						entityData.push_back({{"name", "#BEAT"},
											  {"value", tickToBeat(ts.tick)},
											 });
						entityData.push_back({{"name", "lane"},
											  {"value", (ts.lane - NUM_LANES / 2) / 2.0f},
											 });

						float currentSpeed = 1.0f;
						if (ts.speedProduct)
						{
							if (ts.sublayer_id == 0) // Implicit (inherited from base layer)
							{
								const SpeedChange *curr = nullptr;
								const SpeedChange *next = nullptr;
								for (size_t k = 0; k < parentScs.size(); ++k)
								{
									if (parentScs[k].tick <= ts.tick)
										curr = &parentScs[k];
									if (parentScs[k].tick > ts.tick && (!next || parentScs[k].tick < next->tick))
										next = &parentScs[k];
								}
								if (curr)
								{
									currentSpeed = curr->speed;
									if (curr->interpolation && next)
									{
										float ratio = (float)(ts.tick - curr->tick) / (float)(next->tick - curr->tick);
										currentSpeed = std::lerp(curr->speed, next->speed, ratio);
									}
								}
							}
							else // Explicit (sublayer placed)
							{
								const SerializedSpeedChange *curr = nullptr;
								const SerializedSpeedChange *next = nullptr;
								for (size_t k = 0; k < emitted.size(); ++k)
								{
									if (emitted[k].tick <= ts.tick)
									{
										curr = &emitted[k];
										if (k + 1 < emitted.size())
										{
											next = &emitted[k + 1];
										}
										else
										{
											next = nullptr;
										}
									}
								}
								if (!curr)
								{
									currentSpeed = emitted.empty() ? 1.0f : emitted[0].speed;
								}
								else if (curr->interpolation && next)
								{
									float ratio = (float)(ts.tick - curr->tick) / (float)(next->tick - curr->tick);
									currentSpeed = std::lerp(curr->speed, next->speed, ratio);
								}
								else
								{
									currentSpeed = curr->speed;
								}
							}
						}

						entityData.push_back({{"name", "skip"},
											  {"value", roundFloat(ts.speedProduct ? (ts.skip * currentSpeed) : ts.skip)},
											 });

						if (ts.speedProduct)
						{
							entityData.push_back({{"name", "originalSkip"},
												  {"value", roundFloat(ts.skip)},
												 });
						}

						if (ts.late)
						{
							entityData.push_back({{"name", "mode"},
												  {"value", 1},
												 });
						}

						if (!nextRef.empty())
						{
							entityData.push_back({{"name", "next"},
												  {"ref", nextRef},
												 });
						}

						// Find preceding TimeScaleChange for TimeSkip (omit if none precedes it so it never points at itself)
						std::string prevTSC;
						for (int j = static_cast<int>(i) - 1; j >= 0; --j)
						{
							if (!combinedItems[j].isTimeSkip)
							{
								prevTSC = combinedItems[j].name;
								break;
							}
						}

						if (!prevTSC.empty())
						{
							entityData.push_back({{"name", "prevTimeScaleChange"},
												  {"ref", prevTSC},
												 });
						}

						// Find subsequent TimeScaleChange for TimeSkip
						std::string nextTSC;
						for (size_t j = i + 1; j < combinedItems.size(); ++j)
						{
							if (!combinedItems[j].isTimeSkip)
							{
								nextTSC = combinedItems[j].name;
								break;
							}
						}

						if (!nextTSC.empty())
						{
							entityData.push_back({{"name", "nextTimeScaleChange"},
												  {"ref", nextTSC},
												 });
						}

						nlohmann::json entity;
						entity["name"] = item.name;
						entity["archetype"] = "TimeSkip";
						if (ts.marker > 0)
						{
							entity["marker"] = ts.marker;
							entity["comment"] = ts.comment;
						}
						entity["data"] = entityData;
						entities.push_back(entity);
						entityData.clear();
					}
				}
			} // End of loop over the sublayers
		} // End of loop over the layers

		// Serialize waypoints
		for (const auto &waypoint : score.waypoints)
		{
			entities.push_back(waypoint);
		}

		// Serialize any remaining standalone timeSkips
		for (const auto &[id, timeSkip] : score.timeSkips)
		{
			if (serializedTimeSkipIDs.contains(timeSkip.ID))
			{
				continue;
			}
			nlohmann::json entity;
			entity["name"] = "ts" + std::to_string(timeSkip.ID);
			entity["archetype"] = "TimeSkip";
			if (timeSkip.marker > 0)
			{
				entity["marker"] = timeSkip.marker;
				entity["comment"] = timeSkip.comment;
			}
			nlohmann::json tsData = nlohmann::json::array();
			tsData.push_back({{"name", "#BEAT"}, {"value", tickToBeat(timeSkip.tick)}});
			tsData.push_back({{"name", "skip"}, {"value", timeSkip.skip}});
			tsData.push_back({{"name", "lane"}, {"value", (timeSkip.lane - NUM_LANES / 2) / 2.0f}});
			if (timeSkip.speedProduct)
			{
				tsData.push_back({{"name", "originalSkip"}, {"value", timeSkip.skip}});
			}
			if (timeSkip.late)
			{
				tsData.push_back({{"name", "mode"}, {"value", 1}});
			}
			const auto headSpeedIt = layerHeadSpeedName.find(timeSkip.layer_id);
			if (headSpeedIt != layerHeadSpeedName.end())
			{
				tsData.push_back({{"name", "prevTimeScaleChange"}, {"ref", headSpeedIt->second}});
			}
			entity["data"] = tsData;
			entities.push_back(entity);
		}

		// Serialize Hiders
		int hiderNamingIndex = 0;
		int baseHiderIndex = 0;
		std::map<std::string, std::string> groupHeadNoteHider;
		std::map<std::string, std::string> groupHeadConnectorHider;

		for (const auto &layer : score.layers)
		{
			const auto layerID = &layer - &score.layers[0];
			for (int type = 0; type < 2; ++type) // 0 = NoteHider, 1 = ConnectorHider
			{
				bool isConnector = (type == 1);
				std::string hiderArchetype = isConnector ? "ConnectorHider" : "NoteHider";
				
				// Get base layer hiders
				std::vector<Hider> parentHiders;
				for (const auto &[id, h] : score.hiders)
				{
					if (h.layer_id == layerID && h.sublayer_id == 0 && h.isConnector == isConnector)
						parentHiders.push_back(h);
				}
				std::ranges::sort(parentHiders, [](const Hider &a, const Hider &b) {
					if (a.tick != b.tick) return a.tick < b.tick;
					return a.lane < b.lane;
				});

				// Helper to get active opacity limit for double interpolation
				auto getOpacityLimit = [](const std::vector<Hider>& hds, int tick, bool leftLimit, float defaultVal = 1.0f) -> float {
					if (hds.empty()) return defaultVal;
					if (tick <= hds.front().tick)
					{
						return hds.front().opacity / 100.0f;
					}

					auto it = std::upper_bound(hds.begin(), hds.end(), tick,
						[](int t, const Hider& h) { return t < h.tick; });
					auto active = std::prev(it);

					if (leftLimit && active->tick == tick && active != hds.begin())
					{
						active = std::prev(active);
						it = std::next(active);
					}

					if (!active->interpolation || it == hds.end())
						return active->opacity / 100.0f;

					float t = static_cast<float>(tick - active->tick) / (it->tick - active->tick);
					float v0 = active->opacity / 100.0f;
					float v1 = it->opacity / 100.0f;
					return v0 + t * (v1 - v0);
				};

				std::unordered_set<uint8_t> usedSublayers;
				usedSublayers.insert(0);
				for (const auto sub : score.sublayers)
				{
					int subParent = -1;
					for (const auto& [id, n] : score.notes) if (n.sublayer_id == sub) { subParent = n.layer_id; break; }
					if (subParent == -1) {
						for (const auto& [id, sc] : score.speedChanges) if (sc.sublayer_id == sub) { subParent = sc.layer_id; break; }
					}
					if (subParent == -1) {
						for (const auto& [id, ts] : score.timeSkips) if (ts.sublayer_id == sub) { subParent = ts.layer_id; break; }
					}
					if (subParent == -1) {
						for (const auto& [id, h] : score.hiders) if (h.sublayer_id == sub) { subParent = h.layer_id; break; }
					}

					if (subParent == layerID)
					{
						usedSublayers.insert(sub);
					}
				}

				for (uint8_t sublayerID : usedSublayers)
				{
					std::string groupRef = (sublayerID > 0) ? ("s" + std::to_string(sublayerID)) : ("g" + layer.layer_name);
					std::vector<Hider> sublayerHiders;
					for (const auto &[id, h] : score.hiders)
					{
						if (h.sublayer_id == sublayerID && h.isConnector == isConnector)
							sublayerHiders.push_back(h);
					}
					std::ranges::sort(sublayerHiders, [](const Hider &a, const Hider &b) {
						if (a.tick != b.tick) return a.tick < b.tick;
						return a.lane < b.lane;
					});

					struct SerializedHider
					{
						int tick{0};
						float opacity{1.0f};
						float originalOpacity{1.0f};
						float lane{0.0f};
						float width{1.0f};
						bool interpolation{false};
						bool opacityMultiplication{false};
						bool isExplicit{false};
						int marker{0};
						std::string comment;
						std::string name;
					};
					std::vector<SerializedHider> emitted;

					if (sublayerID == 0)
					{
						std::string hPrefix = isConnector ? "ch" : "nh";
						for (size_t idx = 0; idx < parentHiders.size(); ++idx)
						{
							const auto &h = parentHiders[idx];
							SerializedHider sh;
							sh.tick = h.tick;
							sh.opacity = h.opacity / 100.0f;
							sh.originalOpacity = h.opacity / 100.0f;
							sh.lane = h.lane;
							sh.width = h.width;
							sh.interpolation = h.interpolation;
							sh.opacityMultiplication = h.opacityMultiplication;
							sh.isExplicit = true;
							sh.marker = h.marker;
							sh.comment = h.comment;
							sh.name = hPrefix + std::to_string(baseHiderIndex++);
							if (idx == 0)
							{
								if (!isConnector) groupHeadNoteHider[groupRef] = sh.name;
								else groupHeadConnectorHider[groupRef] = sh.name;
							}
							emitted.push_back(sh);
						}
					}
					else
					{
						std::vector<Hider> parentHidersWithZero = parentHiders;
						std::vector<Hider> sublayerMultHidersWithZero;
						std::vector<Hider> sublayerAddHidersWithZero;

						for (const auto& h : sublayerHiders)
						{
							if (h.opacityMultiplication)
								sublayerMultHidersWithZero.push_back(h);
							else
								sublayerAddHidersWithZero.push_back(h);
						}

						if (parentHidersWithZero.empty())
						{
							Hider h0{};
							h0.ID = -1;
							h0.tick = 0;
							h0.opacity = 100;
							h0.layer_id = layerID;
							h0.sublayer_id = 0;
							h0.isConnector = isConnector;
							h0.interpolation = false;
							parentHidersWithZero.insert(parentHidersWithZero.begin(), h0);
						}
						else if (parentHidersWithZero.front().tick > 0)
						{
							Hider h0 = parentHidersWithZero.front();
							h0.ID = -1;
							h0.tick = 0;
							h0.interpolation = false;
							parentHidersWithZero.insert(parentHidersWithZero.begin(), h0);
						}

						// Multiplicative sublayer hiders (default 100% i.e. 1.0)
						if (sublayerMultHidersWithZero.empty() || sublayerMultHidersWithZero.front().tick > 0)
						{
							Hider h0{};
							h0.ID = -1;
							h0.tick = 0;
							h0.opacity = 100;
							h0.layer_id = layerID;
							h0.sublayer_id = sublayerID;
							h0.isConnector = isConnector;
							h0.interpolation = false;
							h0.opacityMultiplication = true;
							sublayerMultHidersWithZero.insert(sublayerMultHidersWithZero.begin(), h0);
						}

						// Additive sublayer hiders (default 0% i.e. 0.0)
						if (sublayerAddHidersWithZero.empty() || sublayerAddHidersWithZero.front().tick > 0)
						{
							Hider h0{};
							h0.ID = -1;
							h0.tick = 0;
							h0.opacity = 0;
							h0.layer_id = layerID;
							h0.sublayer_id = sublayerID;
							h0.isConnector = isConnector;
							h0.interpolation = false;
							h0.opacityMultiplication = false;
							sublayerAddHidersWithZero.insert(sublayerAddHidersWithZero.begin(), h0);
						}

						std::vector<int> breakpoints;
						for (const auto &h : parentHidersWithZero) breakpoints.push_back(h.tick);
						for (const auto &h : sublayerMultHidersWithZero) breakpoints.push_back(h.tick);
						for (const auto &h : sublayerAddHidersWithZero) breakpoints.push_back(h.tick);
						
						std::ranges::sort(breakpoints);
						auto [bLast, bEnd] = std::ranges::unique(breakpoints);
						breakpoints.erase(bLast, bEnd);

						const std::string subPrefix = (sublayerID > 0) ? ("s" + std::to_string(sublayerID) + (isConnector ? "c" : "n")) : "";
						const int APPROXIMATION_STEP = std::max(1, config.doubleInterpolationDensity);

						// 1. Process intervals for subdivision (Case D)
						for (size_t j = 0; j + 1 < breakpoints.size(); ++j)
						{
							int tStart = breakpoints[j];
							int tEnd = breakpoints[j + 1];

							auto pIt = std::upper_bound(parentHidersWithZero.begin(), parentHidersWithZero.end(), tStart,
								[](int t, const Hider& h) { return t < h.tick; });
							auto activeP = std::prev(pIt);
							bool parentInterpolates = activeP->interpolation && (pIt != parentHidersWithZero.end());

							auto smIt = std::upper_bound(sublayerMultHidersWithZero.begin(), sublayerMultHidersWithZero.end(), tStart,
								[](int t, const Hider& h) { return t < h.tick; });
							auto activeSm = std::prev(smIt);
							bool sublayerMultInterpolates = activeSm->interpolation && (smIt != sublayerMultHidersWithZero.end());

							if (parentInterpolates && sublayerMultInterpolates)
							{
								for (int t = tStart + APPROXIMATION_STEP; t < tEnd; t += APPROXIMATION_STEP)
								{
									float pOpacity = getOpacityLimit(parentHidersWithZero, t, false, 1.0f);
									float smOpacity = getOpacityLimit(sublayerMultHidersWithZero, t, false, 1.0f);
									float saOpacity = getOpacityLimit(sublayerAddHidersWithZero, t, false, 0.0f);
									SerializedHider sh{};
									sh.tick = t;
									sh.opacity = pOpacity * smOpacity + saOpacity;
									sh.originalOpacity = smOpacity + saOpacity;
									sh.interpolation = true;
									sh.lane = 0.0f;
									sh.isExplicit = false;
									sh.name = subPrefix + "i" + std::to_string(hiderNamingIndex++);
									emitted.push_back(sh);
								}
							}
						}

						// 2. Process breakpoints
						for (size_t i = 0; i < breakpoints.size(); ++i)
						{
							int b = breakpoints[i];

							float parentLeft = getOpacityLimit(parentHidersWithZero, b, true, 1.0f);
							float parentRight = getOpacityLimit(parentHidersWithZero, b, false, 1.0f);
							float sublayerMultLeft = getOpacityLimit(sublayerMultHidersWithZero, b, true, 1.0f);
							float sublayerMultRight = getOpacityLimit(sublayerMultHidersWithZero, b, false, 1.0f);
							float sublayerAddLeft = getOpacityLimit(sublayerAddHidersWithZero, b, true, 0.0f);
							float sublayerAddRight = getOpacityLimit(sublayerAddHidersWithZero, b, false, 0.0f);

							float leftSum = parentLeft * sublayerMultLeft + sublayerAddLeft;
							float rightSum = parentRight * sublayerMultRight + sublayerAddRight;

							auto pIt = std::upper_bound(parentHidersWithZero.begin(), parentHidersWithZero.end(), b,
								[](int t, const Hider& h) { return t < h.tick; });
							auto activeP = std::prev(pIt);
							bool parentInterpolates = activeP->interpolation && (pIt != parentHidersWithZero.end());

							auto smIt = std::upper_bound(sublayerMultHidersWithZero.begin(), sublayerMultHidersWithZero.end(), b,
								[](int t, const Hider& h) { return t < h.tick; });
							auto activeSm = std::prev(smIt);
							bool sublayerMultInterpolates = activeSm->interpolation && (smIt != sublayerMultHidersWithZero.end());

							auto saIt = std::upper_bound(sublayerAddHidersWithZero.begin(), sublayerAddHidersWithZero.end(), b,
								[](int t, const Hider& h) { return t < h.tick; });
							auto activeSa = std::prev(saIt);
							bool sublayerAddInterpolates = activeSa->interpolation && (saIt != sublayerAddHidersWithZero.end());

							bool nextSegmentInterpolates = parentInterpolates || sublayerMultInterpolates || sublayerAddInterpolates;

							auto sublayerHIt = std::ranges::find_if(sublayerHiders, [b](const Hider& h) { return h.tick == b; });
							bool hasExplicit = (sublayerHIt != sublayerHiders.end());

							bool isDiscontinuous = (leftSum != rightSum);

							bool prevSegmentInterpolates = false;
							if (b > breakpoints.front())
							{
								auto bIt = std::ranges::find(breakpoints, b);
								int tStart = *std::prev(bIt);

								auto activeP_prev = std::prev(std::upper_bound(parentHidersWithZero.begin(), parentHidersWithZero.end(), tStart,
									[](int t, const Hider& h) { return t < h.tick; }));
								auto pIt_prev = std::upper_bound(parentHidersWithZero.begin(), parentHidersWithZero.end(), tStart,
									[](int t, const Hider& h) { return t < h.tick; });
								bool parentInterpolates_prev = activeP_prev->interpolation && (pIt_prev != parentHidersWithZero.end());

								auto activeSm_prev = std::prev(std::upper_bound(sublayerMultHidersWithZero.begin(), sublayerMultHidersWithZero.end(), tStart,
									[](int t, const Hider& h) { return t < h.tick; }));
								auto smIt_prev = std::upper_bound(sublayerMultHidersWithZero.begin(), sublayerMultHidersWithZero.end(), tStart,
									[](int t, const Hider& h) { return t < h.tick; });
								bool sublayerMultInterpolates_prev = activeSm_prev->interpolation && (smIt_prev != sublayerMultHidersWithZero.end());

								auto activeSa_prev = std::prev(std::upper_bound(sublayerAddHidersWithZero.begin(), sublayerAddHidersWithZero.end(), tStart,
									[](int t, const Hider& h) { return t < h.tick; }));
								auto saIt_prev = std::upper_bound(sublayerAddHidersWithZero.begin(), sublayerAddHidersWithZero.end(), tStart,
									[](int t, const Hider& h) { return t < h.tick; });
								bool sublayerAddInterpolates_prev = activeSa_prev->interpolation && (saIt_prev != sublayerAddHidersWithZero.end());

								prevSegmentInterpolates = parentInterpolates_prev || sublayerMultInterpolates_prev || sublayerAddInterpolates_prev;
							}

							if (isDiscontinuous && prevSegmentInterpolates)
							{
								SerializedHider shPre{};
								shPre.tick = b;
								shPre.opacity = leftSum;
								shPre.originalOpacity = sublayerMultLeft * sublayerAddLeft;
								shPre.interpolation = false;
								shPre.lane = -1000.0f;
								shPre.isExplicit = false;
								shPre.name = subPrefix + "i" + std::to_string(hiderNamingIndex++);
								emitted.push_back(shPre);
							}

							if (hasExplicit)
							{
								for (const auto& h : sublayerHiders)
								{
									if (h.tick == b)
									{
										SerializedHider shExpl{};
										shExpl.tick = b;
										shExpl.opacity = rightSum;
										shExpl.originalOpacity = h.opacity / 100.0f;
										shExpl.lane = h.lane;
										shExpl.width = h.width;
										shExpl.interpolation = h.interpolation;
										shExpl.opacityMultiplication = h.opacityMultiplication;
										shExpl.isExplicit = true;
										shExpl.marker = h.marker;
										shExpl.comment = h.comment;
										shExpl.name = subPrefix + "e" + std::to_string(hiderNamingIndex++);
										emitted.push_back(shExpl);
									}
								}

								auto lastExplicitIt = std::find_if(sublayerHiders.rbegin(), sublayerHiders.rend(), [b](const Hider& h) {
									return h.tick == b;
								});

								if (lastExplicitIt != sublayerHiders.rend() && !lastExplicitIt->interpolation && nextSegmentInterpolates)
								{
									SerializedHider shPost{};
									shPost.tick = b;
									shPost.opacity = rightSum;
									shPost.originalOpacity = sublayerMultRight + sublayerAddRight;
									shPost.interpolation = true;
									shPost.lane = 1000.0f;
									shPost.isExplicit = false;
									shPost.name = subPrefix + "i" + std::to_string(hiderNamingIndex++);
									emitted.push_back(shPost);
								}
							}
							else
							{
								SerializedHider shImpl{};
								shImpl.tick = b;
								shImpl.opacity = rightSum;
								shImpl.originalOpacity = sublayerMultRight + sublayerAddRight;
								shImpl.interpolation = (b == breakpoints.back()) ? false : nextSegmentInterpolates;
								shImpl.lane = 0.0f;
								shImpl.isExplicit = false;
								shImpl.name = subPrefix + "i" + std::to_string(hiderNamingIndex++);
								emitted.push_back(shImpl);
							}
						}

						auto emittedCompare = [](const SerializedHider& a, const SerializedHider& b) {
							if (a.tick != b.tick) return a.tick < b.tick;
							return a.lane < b.lane;
						};
						std::ranges::sort(emitted, emittedCompare);
					}

					if (sublayerID > 0 && !emitted.empty())
					{
						if (!isConnector) groupHeadNoteHider[groupRef] = emitted[0].name;
						else groupHeadConnectorHider[groupRef] = emitted[0].name;
					}

					for (size_t i = 0; i < emitted.size(); ++i)
					{
						const auto &sh = emitted[i];
						std::string nextRef = (i + 1 < emitted.size()) ? emitted[i+1].name : "";

						entityData.push_back({{"name", "#BEAT"},
											  {"value", tickToBeat(sh.tick)}});
						entityData.push_back({{"name", "opacity"},
											  {"value", roundFloat(sh.opacity)}});
						entityData.push_back({{"name", "lane"},
											  {"value", (sh.lane - NUM_LANES / 2) / 2.0f}});
						if (sh.width != 1.0f)
							entityData.push_back({{"name", "width"}, {"value", sh.width}});
						if (sh.interpolation)
							entityData.push_back({{"name", "ease"}, {"value", 1.0f}});
						if (sh.isExplicit)
						{
							entityData.push_back({{"name", "originalOpacity"}, {"value", roundFloat(sh.originalOpacity)}});
							if (sh.opacityMultiplication)
							{
								entityData.push_back({{"name", "opacity_multiplication"}, {"value", 1.0f}});
							}
						}
						if (sublayerID > 0)
						{
							entityData.push_back({{"name", "group"}, {"ref", "s" + std::to_string(sublayerID)}});
						}
						else
						{
							entityData.push_back({{"name", "group"}, {"ref", "g" + layer.layer_name}});
						}
						if (!nextRef.empty())
						{
							entityData.push_back({{"name", "next"}, {"ref", nextRef}});
						}

						nlohmann::json entity;
						entity["name"] = sh.name;
						entity["archetype"] = hiderArchetype;
						if (sh.marker > 0)
						{
							entity["marker"] = sh.marker;
							entity["comment"] = sh.comment;
						}
						entity["data"] = entityData;
						entities.push_back(entity);
						entityData.clear();
					}
				}
			}
		}

		// Post-process TimeScaleGroup entities to attach headNoteHider and headConnectorHider
		for (auto &entity : entities)
		{
			if (entity.contains("archetype") && entity["archetype"] == "TimeScaleGroup")
			{
				std::string groupName = entity["name"];
				if (!entity.contains("data"))
				{
					entity["data"] = nlohmann::json::array();
				}
				if (groupHeadNoteHider.contains(groupName))
				{
					entity["data"].push_back({{"name", "headNoteHider"}, {"ref", groupHeadNoteHider[groupName]}});
				}
				if (groupHeadConnectorHider.contains(groupName))
				{
					entity["data"].push_back({{"name", "headConnectorHider"}, {"ref", groupHeadConnectorHider[groupName]}});
				}
			}
		}

		// Extract the notes into a vector because that's sortable
		std::vector<decltype(score.notes)::mapped_type> notesSortedByID;
		std::ranges::transform(score.notes, std::back_inserter(notesSortedByID), [](const auto &n)
		{
			return n.second;
		});
		// Sort the notes ascendingly by ID (to ensure save file consistency)
		std::ranges::sort(notesSortedByID, {}, &Note::ID);

		// Serialize notes
		for (const auto &note : notesSortedByID)
		{
			entityData.push_back({{"name", "#BEAT"},
								  {"value", tickToBeat(note.tick)},
							     });
			entityData.push_back({{"name", "lane"},
							      {"value", (note.lane - NUM_LANES / 2) / 2},
							     });
			if (note.sublayer_id)
			{
				entityData.push_back({{"name", "group"},
								      {"ref", "s" + std::to_string(note.sublayer_id)},
									 });
			}
			else
			{
				entityData.push_back({{"name", "group"},
								      {"ref", "g" + score.layers[note.layer_id].layer_name},
									 });
			}
			entityData.push_back({{"name", "shortenEarlyWindow"},
								  {"value", note.earlyWindowShortenType},
								 });

			if (!note.hasLine)
			{
				entityData.push_back({{"name", "invert_simline_behaviour"},
									  {"value", 1},
									 });
			}

			if (note.getStepType() != HoldStepType::Hidden)
			{
				entityData.push_back({{"name", "sfx"},
									  {"value", toSfxInt(note.customSoundEffect)},
									 });
			}

			if (note.isHoldStart(score.holdNotes) ||
				(note.parentID != -1 && score.notes.find(note.parentID) != score.notes.end()))
			{
				CustomSoundEffect holdSfx = CustomSoundEffect::Default;
				if (note.isHoldStart(score.holdNotes))
				{
					const auto& hold = score.holdNotes.at(note.ID);
					int nextID = hold.steps.empty() ? hold.hold_end.ID : hold.steps[0].ID;
					if (score.notes.find(nextID) != score.notes.end())
					{
						holdSfx = score.notes.at(nextID).connectorSfx;
					}
				}
				else if (note.parentID != -1 && score.notes.find(note.parentID) != score.notes.end() && score.holdNotes.find(note.parentID) != score.holdNotes.end())
				{
					const auto& hold = score.holdNotes.at(note.parentID);
					auto it = std::find_if(hold.steps.begin(), hold.steps.end(), [&note](const HoldStep& step) {
						return step.ID == note.ID;
					});
					if (it != hold.steps.end())
					{
						int nextID = (it + 1 == hold.steps.end()) ? hold.hold_end.ID : (it + 1)->ID;
						if (score.notes.find(nextID) != score.notes.end())
						{
							holdSfx = score.notes.at(nextID).connectorSfx;
						}
					}
				}

				entityData.push_back({{"name", "holdSfx"},
									  {"value", toSfxInt(holdSfx)},
									 });
			}
			if (note.isFlick())
			{
				entityData.push_back({{"name", "direction"},
									  {"value", note.getFlickDirectionID()},
								     });
			}

			auto noteArchetype = note.getTypeName4Aurora();

			if (note.getType() == NoteType::HoldStart && // Flick starts cannot be hidden
				note.getStepType() == HoldStepType::Hidden)
			{
				noteArchetype = "IgnoredNote";
			}
			else if (note.getType() == NoteType::HoldEnd && // Flick ends cannot be hidden
					 note.getStepType() == HoldStepType::Hidden)
			{
				noteArchetype = "IgnoredNote";
			}
			else if (note.getType() == NoteType::HoldMid ||
				(note.isFlick() && note.parentID != -1))
			{
				if (!score.holdNotes.contains(note.parentID))
				{
					continue;
				}
				const auto &holdStart = score.holdNotes.at(note.parentID);
				const auto pos = holdStart.getHoldStepIndex(note.ID);
				if (pos != -1 &&
					holdStart.steps[pos].step_type == HoldStepType::Hidden)
				{
					noteArchetype = "IgnoredNote";
				}
				if (pos != -1 &&
					holdStart.steps[pos].step_type == HoldStepType::Skip)
				{
					// Replace the lane proper with the calculated lane of the outline, because this is what Sonolus expects
					const auto [holdNoteBelow, holdNoteAbove] = note.getNonSkippedHoldStepNeighbours(score);

					const float ySelf = accumulateDuration(note.tick, TICKS_PER_BEAT, score.tempoChanges);
					const float yBelow = accumulateDuration(holdNoteBelow.value().get().tick, TICKS_PER_BEAT, score.tempoChanges);
					const float yAbove = accumulateDuration(holdNoteAbove.value().get().tick, TICKS_PER_BEAT, score.tempoChanges);
					const float ratio = (ySelf - yBelow) / (yAbove - yBelow);

					const float laneBelow = (holdNoteBelow.value().get().lane - NUM_LANES / 2) / 2.0f;
					const float laneAbove = (holdNoteAbove.value().get().lane - NUM_LANES / 2) / 2.0f;
					
					const auto outlineLane = std::lerp(laneBelow, laneAbove, ratio);
					const auto outlineWidth = std::lerp(holdNoteBelow.value().get().width, holdNoteAbove.value().get().width, ratio);

					// The lane is always the 2nd element in the data array
					entityData[1] =
					{
						{"name", "lane"},
						{"value", outlineLane},
					};

					// This stores the lane of the note, not the lane of the outline (which don't coincide for tilted holds)
					entityData.push_back({{"name", "skip"},
										  {"value", (note.lane - NUM_LANES / 2) / 2},
										 });
				} // Skipped note
			}

			nlohmann::json jEntity;
			jEntity["name"] = std::to_string(note.ID);
			jEntity["archetype"] = noteArchetype;
			jEntity["data"] = entityData;
			
			if (note.marker > 0)
			{
				jEntity["marker"] = note.marker;
				jEntity["comment"] = note.comment;
			}
			
			entities.push_back(jEntity);
			entityData.clear();
		}

		// Create hold connectors
		for (const auto &[id, holdNote] : score.holdNotes)
		{
			// Hold connector without mids
			if (holdNote.steps.empty())
			{
				entityData.push_back({{"name", "head"},
									  {"ref", std::to_string(holdNote.hold_start.ID)},
									 });
				entityData.push_back({{"name", "tail"},
									  {"ref", std::to_string(holdNote.hold_end.ID)},
									 });
			}
			else
			{
				// Hold connector with mids
				const auto firstMid = holdNote.steps.front();
				entityData.push_back({{"name", "head"},
									  {"ref", std::to_string(holdNote.hold_start.ID)},
									 });
				entityData.push_back({{"name", "tail"},
									  {"ref", std::to_string(firstMid.ID)},
									 });
				entityData.push_back({{"name", "next"},
									  {"ref", "h" + std::to_string(firstMid.ID)},
									 });
			}

			entities.push_back({{"name", "h" + std::to_string(holdNote.hold_start.ID)},
								{"archetype", "HoldConnector"},
								{"data", entityData},
							   });
			// Empty the connector data for the eventual mids
			// Even if there are no mids in the current hold, it still needs to be emptied for the next hold
			entityData.clear();

			for (const auto &step : holdNote.steps)
			{
				// Set the previous entity
				if (&step == &holdNote.steps.front())
				{
					// For the first mid set the previous entity to be the hold start
					entityData.push_back({{"name", "prev"},
									      {"ref", "h" + std::to_string(holdNote.hold_start.ID)},
										 });
				}
				else
				{
					// For an intermediate mid set the previous entity to be the previous mid
					const auto previousHoldMid = std::prev(&step);
					entityData.push_back({{"name", "prev"},
										  {"ref", "h" + std::to_string(previousHoldMid->ID)},
										 });
				}

				// The head is always the hold mid ID
				entityData.push_back({{"name", "head"},
									  {"ref", std::to_string(step.ID)},
									  });

				// Set the tail and, if it's the case, the next entity
				if (&step == &holdNote.steps.back())
				{
					// Set the tail of the last mid to the hold end; there will be no next entity in this case
					entityData.push_back({{"name", "tail"},
										  {"ref", std::to_string(holdNote.hold_end.ID)},
										 });
				}
				else
				{
					// Set the tail of an intermediate mid to the next mid
					const auto nextHoldMid = std::next(&step);
					entityData.push_back({{"name", "tail"},
										  {"ref", std::to_string(nextHoldMid->ID)},
										 });

					// For an intermediate mid set the next entity to be the next mid
					entityData.push_back({{"name", "next"},
										  {"ref", "h" + std::to_string(nextHoldMid->ID)},
										 });
				}

				entities.push_back({{"name", "h" + std::to_string(step.ID)},
									{"archetype", "HoldConnector"},
									{"data", entityData}
								   });
				entityData.clear();
			} // End of loop over the mids
		} // End of loop over the holds

		// Create simultaneous lines
		std::vector<std::pair<int, Note>> notesSortedByLane(score.notes.begin(), score.notes.end());
		std::ranges::sort(notesSortedByLane, [](const auto &n1, const auto &n2)
		{
			return n1.second.lane < n2.second.lane;
		});
		auto isSimlineActive = [&score](const Note &n) {
			const bool isDefault = n.isSimlineDefault(score.holdNotes);
			return n.hasLine ? isDefault : !isDefault;
		};

		for (const auto &[id1, note1] : score.notes)
		{
			if (!isSimlineActive(note1))
			{
				continue;
			}

			const auto it = std::ranges::find_if(std::as_const(notesSortedByLane), [&score, &note1, &isSimlineActive](const auto &note2)
			{
				if (!isSimlineActive(note2.second))
				{
					return false;
				}

				if (note2.second.tick != note1.tick)
				{
					return false;
				}

				if (note2.second.layer_id != note1.layer_id)
				{
					return false;
				}

				if (note2.second.sublayer_id != note1.sublayer_id)
				{
					return false;
				}

				if (note2.second.lane <= note1.lane)
				{
					return false;
				}

				return true;
			});

			if (it == notesSortedByLane.cend())
			{
				continue;
			}

			entityData.push_back({{"name", "l"},
									{"ref", std::to_string(note1.ID)},
								});
			entityData.push_back({{"name", "r"},
									{"ref", std::to_string(it->second.ID)},
								});
			entities.push_back({{"archetype", "SimLine"},
								{"data", entityData}
								});
			entityData.clear();
		}

		// Sonolus requires the first two entities to be Initialization and Stage.

		nlohmann::json saveFileRoot;
		saveFileRoot["bgmOffset"] = - score.metadata.musicOffset / 1'000;
		saveFileRoot["entities"] = entities;

		const auto dataToCompress = saveFileRoot.dump();
		std::string compressedSaveFile;

		httplib::detail::gzip_compressor compressor;
		const auto ret = compressor.compress(dataToCompress.c_str(),
											 dataToCompress.size(), 
											 true,
											 [&](const char *compressed_data, const size_t compressed_data_len)
		{
			compressedSaveFile.append(compressed_data, compressed_data_len);
			return true;
		});

		const std::wstring wFilename = IO::mbToWideStr(filename);
		std::ofstream saveFile(wFilename, std::ofstream::binary);
		saveFile << compressedSaveFile;
		saveFile.flush();
		saveFile.close();
	}
}
