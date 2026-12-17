#ifndef _FURY_CONFIG_LAYERS_H_
#define _FURY_CONFIG_LAYERS_H_

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "Fury/ConsoleManager.h"
#include "Macros.h"

namespace fury
{
	// Canonical console variable name -> canonical string value.
	using ConfigVariables = std::map<std::string, std::string>;

	enum class ConfigLayerId
	{
		BaseEngine,
		DefaultEngine,
		LaunchDefaults,
		BaseEditor,
		DefaultEditor,
		EditorValues,
		Environment,
		CommandLine
	};

	// The config layers a console variable resolves from, lowest priority
	// first: hardcoded default, base file, default file, per-launch default
	// override, scene config, editor layers, environment, command line.
	class FURY_API ConfigLayers
	{
	public:
		using WarningHandler = std::function<void(const std::string&)>;

		explicit ConfigLayers(ConsoleManager& manager);

		static ConfigLayers& Instance();

		void SetWarningHandler(WarningHandler handler);

		// Bracket the layer application of a rebuild so render-state setters
		// can defer their pipeline push to the end.
		void SetBatchHooks(std::function<void()> begin, std::function<void()> end);

		// Reads the layer files: base through the asset backend, default
		// files relative to the working directory. A missing file leaves
		// its layer empty.
		void Load(bool editor);
		void ReloadFiles();
		void SetEditor(bool editor);

		const ConfigVariables& Layer(ConfigLayerId id) const;
		void SetLayer(ConfigLayerId id, ConfigVariables values);

		// Records a per-launch or process value in its layer and applies it.
		bool Remember(const std::string& name, const std::string& value, ConsoleSetBy source);

		// True when an editor layer file contains the name.
		bool IsEditorLayerName(const std::string& name) const;

		// The value the layers below the scene resolve to for a name.
		std::string LayerDefault(const std::string& name) const;

		// Applies a stored scene entry to the running session.
		bool ApplyStored(const std::string& name, const std::string& value, std::string& error);

		// Resets every variable to its hardcoded default, then applies the
		// layers below the scene, the scene config, the editor layers,
		// environment and command line.
		void Rebuild(const ConfigVariables* scene, const std::string& sceneLabel);

		// Writes BaseEngine.json and BaseEditor.json from the registry,
		// taking the group to layer mapping from `layersPath`.
		bool GenerateBaseFiles(const std::string& layersPath, const std::string& outputDirectory,
			std::string& error);

		static bool ParseDocument(const std::string& text, ConfigVariables& out,
			std::vector<std::string>& warnings, std::string& error);
		static std::string WriteDocument(const ConfigVariables& variables);
		// False with an empty error when the file does not exist.
		static bool ReadLooseFile(const std::string& path, ConfigVariables& out,
			std::vector<std::string>& warnings, std::string& error);
		// Loose file first, asset backend second: a loose override wins
		// over a packed copy. Returns an empty map when neither exists.
		static ConfigVariables ReadLooseOrPacked(const std::string& path,
			std::vector<std::string>& warnings);
		static bool WriteLooseFile(const std::string& path, const ConfigVariables& variables,
			std::string& error);

	private:
		void Warn(const std::string& text) const;
		void ApplyLayer(const ConfigVariables& values, ConsoleSetBy source, const std::string& label);
		void ApplyScene(const ConfigVariables& values, const std::string& label);
		void ReadInto(const std::string& text, ConfigLayerId id, const std::string& path);
		void LoadFiles();
		ConfigVariables& MutableLayer(ConfigLayerId id);

		ConsoleManager& m_Manager;
		WarningHandler m_WarningHandler;
		std::function<void()> m_BeginBatch;
		std::function<void()> m_EndBatch;
		ConfigVariables m_Layers[8];
		bool m_Editor = false;
		mutable std::mutex m_Mutex;
	};
}

#endif // _FURY_CONFIG_LAYERS_H_
