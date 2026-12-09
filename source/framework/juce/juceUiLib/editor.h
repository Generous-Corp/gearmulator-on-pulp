#pragma once

#include <memory>
#include <string>
#include <vector>
#include <cstdint>

namespace genericUI
{
	class UiObject;

	// The resources of a legacy JSON skin (its object tree, images and fonts), owned by the
	// frontend that loads them: editorJuce.cpp for JUCE
	struct EditorResources;

	class Editor
	{
	public:
		explicit Editor();
		Editor(const Editor&) = delete;
		Editor(Editor&&) = delete;

		Editor& operator = (const Editor&) = delete;
		Editor& operator = (Editor&&) = delete;

		// Loads a legacy JSON skin (implemented by the frontend, see editorJuce.cpp)
		void create(const std::string& _jsonFilename);

		float getScale() const { return m_scale; }

		virtual void setPerInstanceConfig(const std::vector<uint8_t>& _data) {}
		virtual void getPerInstanceConfig(std::vector<uint8_t>& _data) {}

		// The object tree of the JSON skin loaded by create() (implemented by the frontend)
		const UiObject& getRootObject() const;

		void initRootScale(const float _scale) { m_scale = _scale; }

		virtual const char* getResourceByFilename(const std::string& _name, uint32_t& _dataSize) = 0;

		EditorResources* getResources() const { return m_resources.get(); }

	private:
		std::string m_jsonFilename;

		// shared_ptr: it carries its deleter, so this header needs no complete type
		std::shared_ptr<EditorResources> m_resources;

		float m_scale = 1.0f;
	};
}
