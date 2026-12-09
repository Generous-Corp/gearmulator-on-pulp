#pragma once

// Drag and drop inside the document on RmlUi's own drag events: an element whose
// `drag` style is clone or drag-drop is a drag source, an element that accepts drops
// is a drag target. Mirrors juceRmlUi::DragData, DragSource and DragTarget.
//
// A source creates its payload when the drag starts and keeps it until the drag ends;
// a target asks the source's payload whether it can take it, follows the pointer over
// itself in thirds (top/center/bottom, and left/center/right when enabled), shows that
// as the pseudo classes :dragovertop, :dragovercenter, ... and :shift (Shift held), and
// is handed the payload on drop.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <RmlUi/Core/EventListener.h>

namespace Rml
{
	class Context;
	class Element;
	class ElementDocument;
	class Event;
}

namespace pulpPatchManagerUi::rml
{
	struct DragData
	{
		DragData() = default;
		DragData(const DragData&) = delete;
		DragData& operator = (const DragData&) = delete;
		virtual ~DragData() = default;

		// whether the payload can leave the editor as files, and the files it leaves as
		virtual bool canExportAsFiles() const { return false; }
		virtual bool getFilesForExport(std::vector<std::string>& /*_files*/, bool& /*_filesAreTemporary*/) { return false; }
	};

	// files dragged into the editor from outside
	struct FileDragData final : DragData
	{
		std::vector<std::string> files;
	};

	class DragSource
	{
	public:
		explicit DragSource(Rml::Element* _element = nullptr);
		DragSource(const DragSource&) = delete;
		DragSource& operator = (const DragSource&) = delete;
		virtual ~DragSource();

		bool init(Rml::Element* _element);
		// stops listening to the element; an owner whose members own the element calls this first, as
		// members die before base classes
		void release();

		virtual std::unique_ptr<DragData> createDragData() = 0;

		DragData* getDragData() const { return m_data.get(); }
		Rml::Element* getSourceElement() const { return m_element; }

		static DragSource* fromElement(const Rml::Element* _element);

		// the source of the drag an event belongs to (the event's drag_element), or null
		static DragSource* fromEvent(const Rml::Event& _event);
		static Rml::Element* dragElement(const Rml::Event& _event);

		// the drag currently running in the document, if its source is one of these
		static DragSource* current();

	private:
		class Listener final : public Rml::EventListener
		{
		public:
			explicit Listener(DragSource& _owner) : m_owner(_owner) {}
			void ProcessEvent(Rml::Event& _event) override;
		private:
			DragSource& m_owner;
		};

		void onDragStart();
		void onDragEnd();

		Rml::Element* m_element = nullptr;
		std::unique_ptr<DragData> m_data;
		Listener m_listener{*this};
	};

	class DragTarget
	{
	public:
		enum class Location : uint8_t
		{
			None,
			Left, Center, Right,
			Top = Left, Bottom = Right
		};

		explicit DragTarget(Rml::Element* _element = nullptr);
		DragTarget(const DragTarget&) = delete;
		DragTarget& operator = (const DragTarget&) = delete;
		virtual ~DragTarget();

		bool init(Rml::Element* _element);
		void release();	// see DragSource::release

		// what may be dropped here; by default, a file payload asks canDropFiles and anything else is accepted
		virtual bool canDrop(const Rml::Event& _event, const DragSource* _source);
		virtual bool canDropFiles(const Rml::Event& _event, const std::vector<std::string>& _files);

		virtual void drop(const Rml::Event& /*_event*/, const DragSource* /*_source*/, const DragData* /*_data*/) {}
		virtual void dropFiles(const Rml::Event& /*_event*/, const FileDragData* /*_data*/, const std::vector<std::string>& /*_files*/) {}

		// which thirds of the element tell drop locations apart; vertical only by default
		void setAllowLocations(bool _horizontal, bool _vertical) { m_horizontal = _horizontal; m_vertical = _vertical; }
		void setAllowShift(bool _allow) { m_allowShift = _allow; }

		Location getDragLocationH() const { return m_locationH; }
		Location getDragLocationV() const { return m_locationV; }

		static DragTarget* fromElement(const Rml::Element* _element);

		Rml::Element* getTargetElement() const { return m_element; }

	private:
		class Listener final : public Rml::EventListener
		{
		public:
			explicit Listener(DragTarget& _owner) : m_owner(_owner) {}
			void ProcessEvent(Rml::Event& _event) override;
		private:
			DragTarget& m_owner;
		};

		void onDragOver(const Rml::Event& _event);
		void onDragMove(const Rml::Event& _event);
		void onDragOut(const Rml::Event& _event);
		void onDragDrop(const Rml::Event& _event);
		void onKey(const Rml::Event& _event);
		void stop();
		void update(const Rml::Event& _event);
		void setLocationClass(const std::string& _class);
		void setShift(bool _shift);

		Rml::Element* m_element = nullptr;
		Rml::Element* m_keyRoot = nullptr;
		DragSource* m_source = nullptr;
		bool m_horizontal = false;
		bool m_vertical = true;
		bool m_allowShift = true;
		bool m_shift = false;
		Location m_locationH = Location::None;
		Location m_locationV = Location::None;
		std::string m_locationClass;
		Listener m_listener{*this};
		Listener m_keyListener{*this};
	};

	// Files dragged into the editor from outside. A temporary element under the pointer carries the files
	// as a drag source, and the pointer is driven through the context, so the document's targets see an
	// ordinary drag: canDropFiles decides, dropFiles takes them. Mirrors juceRmlUi::RmlDrag's file drags.
	// Points are in the space the host gives the context its pointer moves in. enter is true when the drag
	// started.
	class ExternalFileDrag
	{
	public:
		ExternalFileDrag();
		ExternalFileDrag(const ExternalFileDrag&) = delete;
		ExternalFileDrag& operator = (const ExternalFileDrag&) = delete;
		~ExternalFileDrag();

		bool enter(Rml::ElementDocument& _document, const std::vector<std::string>& _files, int _x, int _y);
		void move(int _x, int _y);
		void drop(int _x, int _y);
		void exit();
		bool active() const { return m_element != nullptr; }

	private:
		class Source;
		void remove();

		Rml::Context* m_context = nullptr;
		Rml::Element* m_element = nullptr;
		std::unique_ptr<Source> m_source;
	};
}
