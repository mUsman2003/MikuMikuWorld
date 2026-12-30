#include "ScoreEditorWindows.h"
#include "ScorePreviewWindow.h"
#include "SonolusImporter.h"
#include "TimingEditorWindow.h"

namespace MikuMikuWorld
{
	class ScoreEditor
	{
		ScoreContext context{};
		EditArgs edit{};
		std::unique_ptr<Renderer> renderer;
		PresetManager presetManager;
		ScoreEditorTimeline timeline{context, renderer};
		ScorePropertiesWindow propertiesWindow{};
		ScoreNotePropertiesWindow notePropertiesWindow{};
		PresetsWindow presetsWindow{};
		OptionsWindow optionsWindow{};
		DebugWindow debugWindow{};
		LayersWindow layersWindow{};
		WaypointsWindow waypointsWindow{};
		SettingsWindow settingsWindow{};
		RecentFileNotFoundDialog recentFileNotFoundDialog{};
		AboutDialog aboutDialog{};
		FirstLaunchDialog firstLaunchDialog{};
		CopyHistoryManager copyHistoryManager;
		CopyHistoryWindow copyHistoryWindow{};
		ScorePreviewWindow previewWindow{};
		SonolusImporter sonolusImporter{};
		TimingEditorWindow timingEditorWindow{};
		Stopwatch autoSaveTimer;
		std::string autoSavePath;
		bool showImGuiDemoWindow;

		bool save(const std::string filename);
		void updateRecentFilesList(const std::string& entry);
		bool saveAs();
		void autoSave();
		int deleteOldAutoSave(const int count) const;
		void drawMenubar();
		void drawToolbar();
		void help();

	  public:
		ScoreEditor();

		void update();
		void create();
		void open();
		void loadScore(const std::string filename);
		void loadMusic(const std::string filename);
		bool trySave(const std::string);
		void loadPresets(const std::string path);
		void savePresets(const std::string path);
		void writeSettings();
		void uninitialize();
		std::string_view getWorkingFilename() const;
		bool isUpToDate() const;
	};
}
