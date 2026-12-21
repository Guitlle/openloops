/*
 * Vst3PluginInstance.cpp - Live VST3 plugin instance implementation
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "Vst3PluginInstance.h"
#include "Hardware.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <variant>

#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QMetaObject>
#include <QPointer>
#include <QResizeEvent>
#include <QSocketNotifier>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QWidget>

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstattributes.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstpluginterfacesupport.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstunits.h"

#include "Vst3LibraryHandle.h"
#include "Vst3Manager.h"

// Must stay last: pulls in <X11/Xlib.h> (runtime-loaded) and scrubs its macros
#include "../X11Api.h"

namespace lmms
{

namespace
{

using namespace Steinberg;
using namespace Steinberg::Vst;

std::string tcharToUtf8(const TChar* src, size_t maxLen = 256)
{
	if (!src) { return {}; }
	size_t len = 0;
	while (len < maxLen && src[len] != 0) { ++len; }
	return QString::fromUtf16(reinterpret_cast<const char16_t*>(src), static_cast<qsizetype>(len)).toStdString();
}

void utf8ToTChar(const std::string& src, TChar* dst, size_t dstCap)
{
	if (!dst || dstCap == 0) { return; }
	const QString qs = QString::fromStdString(src);
	const auto u16 = qs.utf16();
	const size_t n = std::min<size_t>(static_cast<size_t>(qs.size()), dstCap - 1);
	for (size_t i = 0; i < n; ++i)
	{
		dst[i] = static_cast<TChar>(u16[i]);
	}
	dst[n] = 0;
}

// ---------------------------------------------------------------------------
// HostAttributeList & HostMessage (for split Processor <-> Controller comms)
// ---------------------------------------------------------------------------
class HostAttributeList final : public IAttributeList
{
public:
	HostAttributeList() = default;
	~HostAttributeList() = default;

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IAttributeList::iid))
		{
			addRef();
			*obj = static_cast<IAttributeList*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API setInt(AttrID id, int64 value) override
	{
		if (!id) { return kInvalidArgument; }
		m_attrs[id] = value;
		return kResultOk;
	}
	tresult PLUGIN_API getInt(AttrID id, int64& value) override
	{
		if (!id) { return kInvalidArgument; }
		auto it = m_attrs.find(id);
		if (it == m_attrs.end() || !std::holds_alternative<int64>(it->second)) { return kResultFalse; }
		value = std::get<int64>(it->second);
		return kResultOk;
	}
	tresult PLUGIN_API setFloat(AttrID id, double value) override
	{
		if (!id) { return kInvalidArgument; }
		m_attrs[id] = value;
		return kResultOk;
	}
	tresult PLUGIN_API getFloat(AttrID id, double& value) override
	{
		if (!id) { return kInvalidArgument; }
		auto it = m_attrs.find(id);
		if (it == m_attrs.end() || !std::holds_alternative<double>(it->second)) { return kResultFalse; }
		value = std::get<double>(it->second);
		return kResultOk;
	}
	tresult PLUGIN_API setString(AttrID id, const TChar* string) override
	{
		if (!id || !string) { return kInvalidArgument; }
		std::u16string s;
		for (size_t i = 0; string[i] != 0; ++i)
		{
			s.push_back(static_cast<char16_t>(string[i]));
		}
		m_attrs[id] = std::move(s);
		return kResultOk;
	}
	tresult PLUGIN_API getString(AttrID id, TChar* string, uint32 sizeInBytes) override
	{
		if (!id || !string || sizeInBytes < sizeof(TChar)) { return kInvalidArgument; }
		auto it = m_attrs.find(id);
		if (it == m_attrs.end() || !std::holds_alternative<std::u16string>(it->second)) { return kResultFalse; }
		const auto& s = std::get<std::u16string>(it->second);
		const size_t maxChars = (sizeInBytes / sizeof(TChar)) - 1;
		const size_t n = std::min(s.size(), maxChars);
		for (size_t i = 0; i < n; ++i) { string[i] = static_cast<TChar>(s[i]); }
		string[n] = 0;
		return kResultOk;
	}
	tresult PLUGIN_API setBinary(AttrID id, const void* data, uint32 sizeInBytes) override
	{
		if (!id || (!data && sizeInBytes > 0)) { return kInvalidArgument; }
		std::vector<uint8_t> buf(sizeInBytes);
		if (sizeInBytes > 0) { std::memcpy(buf.data(), data, sizeInBytes); }
		m_attrs[id] = std::move(buf);
		return kResultOk;
	}
	tresult PLUGIN_API getBinary(AttrID id, const void*& data, uint32& sizeInBytes) override
	{
		if (!id) { return kInvalidArgument; }
		auto it = m_attrs.find(id);
		if (it == m_attrs.end() || !std::holds_alternative<std::vector<uint8_t>>(it->second)) { return kResultFalse; }
		const auto& buf = std::get<std::vector<uint8_t>>(it->second);
		data = buf.empty() ? nullptr : buf.data();
		sizeInBytes = static_cast<uint32>(buf.size());
		return kResultOk;
	}

private:
	using Value = std::variant<int64, double, std::u16string, std::vector<uint8_t>>;
	std::atomic<int32> m_refCount{1};
	std::map<std::string, Value> m_attrs;
};

class HostMessage final : public IMessage
{
public:
	HostMessage()
		: m_attributes(new HostAttributeList())
	{
	}
	~HostMessage()
	{
		if (m_attributes) { m_attributes->release(); }
	}

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IMessage::iid))
		{
			addRef();
			*obj = static_cast<IMessage*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	FIDString PLUGIN_API getMessageID() override { return m_messageId.c_str(); }
	void PLUGIN_API setMessageID(FIDString id) override { m_messageId = id ? id : ""; }
	IAttributeList* PLUGIN_API getAttributes() override { return m_attributes; }

private:
	std::atomic<int32> m_refCount{1};
	std::string m_messageId;
	HostAttributeList* m_attributes = nullptr;
};

// ---------------------------------------------------------------------------
// Main-thread helpers
// ---------------------------------------------------------------------------
bool onMainThread()
{
	auto* app = QCoreApplication::instance();
	return !app || QThread::currentThread() == app->thread();
}

void retireQObject(QObject* obj)
{
	if (!obj) { return; }
	obj->disconnect();
	if (QCoreApplication::instance()) { obj->deleteLater(); }
	else { delete obj; }
}

// ---------------------------------------------------------------------------
// HostRunLoop (Steinberg::Linux::IRunLoop on top of the Qt event loop)
// ---------------------------------------------------------------------------
//! Plugins register fd handlers (e.g. their own X11 connection) and timers here.
//! Handlers are not ref-counted (matching the SDK editorhost); entries are looked up
//! by id on every dispatch so a handler may safely unregister itself from its callback.
class HostRunLoop final : public Linux::IRunLoop
{
public:
	HostRunLoop() = default;
	~HostRunLoop() { clearAll(); }

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, Linux::IRunLoop::iid))
		{
			addRef();
			*obj = static_cast<Linux::IRunLoop*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* handler, Linux::FileDescriptor fd) override
	{
		if (!handler || fd < 0) { return kInvalidArgument; }
		if (!QCoreApplication::instance() || !onMainThread())
		{
			qWarning() << "VST3 IRunLoop: registerEventHandler called off the main thread; ignored";
			return kResultFalse;
		}
		Entry e;
		e.id = m_nextId++;
		e.eventHandler = handler;
		e.fd = fd;
		auto* notifier = new QSocketNotifier(fd, QSocketNotifier::Read);
		e.object = notifier;
		const uint64_t id = e.id;
		QObject::connect(notifier, &QSocketNotifier::activated, notifier, [this, id]() { dispatch(id); });
		m_entries.push_back(e);
		return kResultTrue;
	}

	tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* handler) override
	{
		if (!handler) { return kInvalidArgument; }
		removeIf([handler](const Entry& e) { return e.eventHandler == handler; });
		return kResultTrue;
	}

	tresult PLUGIN_API registerTimer(Linux::ITimerHandler* handler, Linux::TimerInterval milliseconds) override
	{
		if (!handler) { return kInvalidArgument; }
		if (!QCoreApplication::instance() || !onMainThread())
		{
			qWarning() << "VST3 IRunLoop: registerTimer called off the main thread; ignored";
			return kResultFalse;
		}
		Entry e;
		e.id = m_nextId++;
		e.timerHandler = handler;
		auto* timer = new QTimer();
		timer->setInterval(static_cast<int>(std::clamp<Linux::TimerInterval>(milliseconds, 1, 60000)));
		e.object = timer;
		const uint64_t id = e.id;
		QObject::connect(timer, &QTimer::timeout, timer, [this, id]() { dispatch(id); });
		m_entries.push_back(e);
		timer->start();
		return kResultTrue;
	}

	tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* handler) override
	{
		if (!handler) { return kInvalidArgument; }
		removeIf([handler](const Entry& e) { return e.timerHandler == handler; });
		return kResultTrue;
	}

	void clearAll()
	{
		auto entries = std::move(m_entries);
		m_entries.clear();
		for (auto& e : entries) { retire(e); }
	}

	size_t registrationCount() const { return m_entries.size(); }

private:
	struct Entry
	{
		uint64_t id = 0;
		Linux::IEventHandler* eventHandler = nullptr;
		Linux::ITimerHandler* timerHandler = nullptr;
		Linux::FileDescriptor fd = -1;
		QObject* object = nullptr;
	};

	static void retire(Entry& e)
	{
		if (auto* n = qobject_cast<QSocketNotifier*>(e.object)) { n->setEnabled(false); }
		if (auto* t = qobject_cast<QTimer*>(e.object)) { t->stop(); }
		retireQObject(e.object);
		e.object = nullptr;
	}

	template<typename Pred>
	void removeIf(Pred pred)
	{
		for (auto it = m_entries.begin(); it != m_entries.end();)
		{
			if (pred(*it))
			{
				Entry e = *it;
				it = m_entries.erase(it);
				retire(e);
			}
			else { ++it; }
		}
	}

	void dispatch(uint64_t id)
	{
		const auto it = std::find_if(m_entries.begin(), m_entries.end(),
			[id](const Entry& e) { return e.id == id; });
		if (it == m_entries.end()) { return; }
		// Copy before calling out: the handler may (un)register entries re-entrantly
		const Entry e = *it;
		if (e.eventHandler) { e.eventHandler->onFDIsSet(e.fd); }
		else if (e.timerHandler) { e.timerHandler->onTimer(); }
	}

	std::atomic<int32> m_refCount{1};
	std::vector<Entry> m_entries;
	uint64_t m_nextId = 1;
};

// ---------------------------------------------------------------------------
// HostPlugFrame (IPlugFrame + Linux::IRunLoop via queryInterface)
// ---------------------------------------------------------------------------
class HostPlugFrame final : public IPlugFrame
{
public:
	HostPlugFrame(Vst3PluginInstance* owner, HostRunLoop* runLoop)
		: m_owner(owner)
		, m_runLoop(runLoop)
	{
		if (m_runLoop) { m_runLoop->addRef(); }
	}
	~HostPlugFrame()
	{
		if (m_runLoop) { m_runLoop->release(); }
	}

	void detachOwner() { m_owner = nullptr; }

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPlugFrame::iid))
		{
			addRef();
			*obj = static_cast<IPlugFrame*>(this);
			return kResultOk;
		}
		if (m_runLoop && FUnknownPrivate::iidEqual(_iid, Linux::IRunLoop::iid))
		{
			m_runLoop->addRef();
			*obj = static_cast<Linux::IRunLoop*>(m_runLoop);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API resizeView(IPlugView*, ViewRect* newSize) override
	{
		if (!newSize) { return kInvalidArgument; }
		if (!m_owner) { return kResultFalse; }
		return m_owner->handleViewResizeRequest(newSize->getWidth(), newSize->getHeight())
			? kResultTrue : kResultFalse;
	}

private:
	std::atomic<int32> m_refCount{1};
	Vst3PluginInstance* m_owner = nullptr;
	HostRunLoop* m_runLoop = nullptr;
};

// ---------------------------------------------------------------------------
// Host-owned floating editor window (X11 QPA, used when no embed container is given)
// ---------------------------------------------------------------------------
class Vst3EditorWindow final : public QWidget
{
public:
	Vst3EditorWindow()
		: QWidget(nullptr, Qt::Window)
	{
		setAttribute(Qt::WA_NativeWindow, true);
		setAttribute(Qt::WA_DontCreateNativeAncestors, true);
	}

	std::function<void()> onCloseRequested;
	std::function<void(int, int)> onResized;

protected:
	void closeEvent(QCloseEvent* event) override
	{
		if (onCloseRequested)
		{
			event->ignore();
			onCloseRequested();
			return;
		}
		QWidget::closeEvent(event);
	}

	void resizeEvent(QResizeEvent* event) override
	{
		QWidget::resizeEvent(event);
		if (onResized) { onResized(event->size().width(), event->size().height()); }
	}
};

// ---------------------------------------------------------------------------
// HostApplication (IHostApplication + IPlugInterfaceSupport [+ Linux::IRunLoop])
// ---------------------------------------------------------------------------
class HostApplication final : public IHostApplication, public IPlugInterfaceSupport
{
public:
	explicit HostApplication(HostRunLoop* runLoop)
		: m_runLoop(runLoop)
	{
		if (m_runLoop) { m_runLoop->addRef(); }
	}
	~HostApplication()
	{
		if (m_runLoop) { m_runLoop->release(); }
	}

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IHostApplication::iid))
		{
			addRef();
			*obj = static_cast<IHostApplication*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IPlugInterfaceSupport::iid))
		{
			addRef();
			*obj = static_cast<IPlugInterfaceSupport*>(this);
			return kResultOk;
		}
		// Linux hosts may expose the run loop through the host context as well
		if (m_runLoop && FUnknownPrivate::iidEqual(_iid, Linux::IRunLoop::iid))
		{
			m_runLoop->addRef();
			*obj = static_cast<Linux::IRunLoop*>(m_runLoop);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API getName(String128 name) override
	{
		utf8ToTChar("OpenLoops Studio", name, 128);
		return kResultOk;
	}

	tresult PLUGIN_API createInstance(TUID cid, TUID _iid, void** obj) override
	{
		if (!obj) { return kInvalidArgument; }
		*obj = nullptr;
		if (FUnknownPrivate::iidEqual(cid, IMessage::iid) && FUnknownPrivate::iidEqual(_iid, IMessage::iid))
		{
			*obj = static_cast<IMessage*>(new HostMessage());
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(cid, IAttributeList::iid) && FUnknownPrivate::iidEqual(_iid, IAttributeList::iid))
		{
			*obj = static_cast<IAttributeList*>(new HostAttributeList());
			return kResultOk;
		}
		return kNotImplemented;
	}

	tresult PLUGIN_API isPlugInterfaceSupported(const TUID _iid) override
	{
		if (FUnknownPrivate::iidEqual(_iid, IComponent::iid)
			|| FUnknownPrivate::iidEqual(_iid, IAudioProcessor::iid)
			|| FUnknownPrivate::iidEqual(_iid, IEditController::iid)
			|| FUnknownPrivate::iidEqual(_iid, IConnectionPoint::iid)
			|| FUnknownPrivate::iidEqual(_iid, IMidiMapping::iid)
			|| FUnknownPrivate::iidEqual(_iid, IUnitInfo::iid)
			|| FUnknownPrivate::iidEqual(_iid, IComponentHandler::iid)
			|| FUnknownPrivate::iidEqual(_iid, IComponentHandler2::iid)
			|| FUnknownPrivate::iidEqual(_iid, IMessage::iid)
			|| FUnknownPrivate::iidEqual(_iid, IAttributeList::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPlugView::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPlugFrame::iid)
			|| FUnknownPrivate::iidEqual(_iid, Linux::IRunLoop::iid))
		{
			return kResultTrue;
		}
		return kResultFalse;
	}

private:
	std::atomic<int32> m_refCount{1};
	HostRunLoop* m_runLoop = nullptr;
};

// ---------------------------------------------------------------------------
// HostComponentHandler (IComponentHandler + IComponentHandler2)
// ---------------------------------------------------------------------------
class HostComponentHandler final : public IComponentHandler, public IComponentHandler2
{
public:
	explicit HostComponentHandler(Vst3PluginInstance* owner)
		: m_owner(owner)
	{
	}
	~HostComponentHandler() = default;

	void detachOwner() { m_owner.store(nullptr, std::memory_order_release); }

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IComponentHandler::iid))
		{
			addRef();
			*obj = static_cast<IComponentHandler*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IComponentHandler2::iid))
		{
			addRef();
			*obj = static_cast<IComponentHandler2*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API beginEdit(ParamID id) override
	{
		if (auto* owner = m_owner.load(std::memory_order_acquire))
		{
			owner->notifyBeginEdit(id);
		}
		return kResultOk;
	}

	tresult PLUGIN_API performEdit(ParamID id, ParamValue valueNormalized) override
	{
		if (auto* owner = m_owner.load(std::memory_order_acquire))
		{
			owner->notifyPerformEdit(id, valueNormalized);
		}
		return kResultOk;
	}

	tresult PLUGIN_API endEdit(ParamID id) override
	{
		if (auto* owner = m_owner.load(std::memory_order_acquire))
		{
			owner->notifyEndEdit(id);
		}
		return kResultOk;
	}

	tresult PLUGIN_API restartComponent(int32 flags) override
	{
		if (auto* owner = m_owner.load(std::memory_order_acquire))
		{
			owner->notifyRestartComponent(flags);
		}
		return kResultOk;
	}

	tresult PLUGIN_API setDirty(TBool) override { return kResultOk; }
	tresult PLUGIN_API requestOpenEditor(FIDString) override { return kResultFalse; }
	tresult PLUGIN_API startGroupEdit() override { return kResultOk; }
	tresult PLUGIN_API finishGroupEdit() override { return kResultOk; }

private:
	std::atomic<int32> m_refCount{1};
	std::atomic<Vst3PluginInstance*> m_owner{nullptr};
};

// ---------------------------------------------------------------------------
// HostMemoryStream (IBStream for state save/restore)
// ---------------------------------------------------------------------------
class HostMemoryStream final : public IBStream
{
public:
	HostMemoryStream() = default;
	explicit HostMemoryStream(std::span<const uint8_t> initialData)
		: m_data(initialData.begin(), initialData.end())
	{
	}

	const std::vector<uint8_t>& bytes() const { return m_data; }

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IBStream::iid))
		{
			addRef();
			*obj = static_cast<IBStream*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API read(void* buffer, int32 numBytes, int32* numBytesRead) override
	{
		if (numBytes < 0 || (!buffer && numBytes > 0)) { return kInvalidArgument; }
		const int64 avail = static_cast<int64>(m_data.size()) - m_pos;
		const int32 toRead = avail > 0 ? static_cast<int32>(std::min<int64>(avail, numBytes)) : 0;
		if (toRead > 0)
		{
			std::memcpy(buffer, m_data.data() + m_pos, static_cast<size_t>(toRead));
			m_pos += toRead;
		}
		if (numBytesRead) { *numBytesRead = toRead; }
		return kResultOk;
	}

	tresult PLUGIN_API write(void* buffer, int32 numBytes, int32* numBytesWritten) override
	{
		if (numBytes < 0 || (!buffer && numBytes > 0)) { return kInvalidArgument; }
		if (numBytes > 0)
		{
			const size_t endPos = static_cast<size_t>(m_pos) + static_cast<size_t>(numBytes);
			if (endPos > m_data.size()) { m_data.resize(endPos); }
			std::memcpy(m_data.data() + m_pos, buffer, static_cast<size_t>(numBytes));
			m_pos += numBytes;
		}
		if (numBytesWritten) { *numBytesWritten = numBytes; }
		return kResultOk;
	}

	tresult PLUGIN_API seek(int64 pos, int32 mode, int64* result) override
	{
		int64 target = m_pos;
		switch (mode)
		{
		case kIBSeekSet: target = pos; break;
		case kIBSeekCur: target = m_pos + pos; break;
		case kIBSeekEnd: target = static_cast<int64>(m_data.size()) + pos; break;
		default: return kInvalidArgument;
		}
		if (target < 0) { target = 0; }
		m_pos = target;
		if (result) { *result = m_pos; }
		return kResultOk;
	}

	tresult PLUGIN_API tell(int64* pos) override
	{
		if (!pos) { return kInvalidArgument; }
		*pos = m_pos;
		return kResultOk;
	}

private:
	std::atomic<int32> m_refCount{1};
	std::vector<uint8_t> m_data;
	int64 m_pos = 0;
};

// ---------------------------------------------------------------------------
// Preallocated Audio-Thread IEventList & IParameterChanges
// ---------------------------------------------------------------------------
class HostEventList final : public IEventList
{
public:
	HostEventList() { m_events.reserve(256); }

	void clear() { m_events.clear(); }

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IEventList::iid))
		{
			*obj = static_cast<IEventList*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef() override { return 1; }
	uint32 PLUGIN_API release() override { return 1; }

	int32 PLUGIN_API getEventCount() override { return static_cast<int32>(m_events.size()); }
	tresult PLUGIN_API getEvent(int32 index, Event& e) override
	{
		if (index < 0 || static_cast<size_t>(index) >= m_events.size()) { return kInvalidArgument; }
		e = m_events[static_cast<size_t>(index)];
		return kResultOk;
	}
	tresult PLUGIN_API addEvent(Event& e) override
	{
		if (m_events.size() >= m_events.capacity()) { return kOutOfMemory; }
		m_events.push_back(e);
		return kResultOk;
	}

private:
	std::vector<Event> m_events;
};

class HostParamValueQueue final : public IParamValueQueue
{
public:
	struct Point
	{
		int32 sampleOffset = 0;
		ParamValue value = 0.0;
	};

	HostParamValueQueue() { m_points.reserve(64); }

	void reset(ParamID id)
	{
		m_id = id;
		m_points.clear();
	}

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IParamValueQueue::iid))
		{
			*obj = static_cast<IParamValueQueue*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef() override { return 1; }
	uint32 PLUGIN_API release() override { return 1; }

	ParamID PLUGIN_API getParameterId() override { return m_id; }
	int32 PLUGIN_API getPointCount() override { return static_cast<int32>(m_points.size()); }
	tresult PLUGIN_API getPoint(int32 index, int32& sampleOffset, ParamValue& value) override
	{
		if (index < 0 || static_cast<size_t>(index) >= m_points.size()) { return kInvalidArgument; }
		const auto& pt = m_points[static_cast<size_t>(index)];
		sampleOffset = pt.sampleOffset;
		value = pt.value;
		return kResultOk;
	}
	tresult PLUGIN_API addPoint(int32 sampleOffset, ParamValue value, int32& index) override
	{
		// Keep points ordered by sampleOffset without RT heap allocation
		for (size_t i = 0; i < m_points.size(); ++i)
		{
			if (m_points[i].sampleOffset == sampleOffset)
			{
				m_points[i].value = value;
				index = static_cast<int32>(i);
				return kResultOk;
			}
			if (m_points[i].sampleOffset > sampleOffset)
			{
				if (m_points.size() >= m_points.capacity()) { return kOutOfMemory; }
				m_points.insert(m_points.begin() + static_cast<ptrdiff_t>(i), Point{sampleOffset, value});
				index = static_cast<int32>(i);
				return kResultOk;
			}
		}
		if (m_points.size() >= m_points.capacity()) { return kOutOfMemory; }
		index = static_cast<int32>(m_points.size());
		m_points.push_back(Point{sampleOffset, value});
		return kResultOk;
	}

private:
	ParamID m_id = kNoParamId;
	std::vector<Point> m_points;
};

class HostParameterChanges final : public IParameterChanges
{
public:
	HostParameterChanges()
	{
		m_queues.resize(256);
	}

	void clear() { m_usedCount = 0; }

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IParameterChanges::iid))
		{
			*obj = static_cast<IParameterChanges*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef() override { return 1; }
	uint32 PLUGIN_API release() override { return 1; }

	int32 PLUGIN_API getParameterCount() override { return static_cast<int32>(m_usedCount); }
	IParamValueQueue* PLUGIN_API getParameterData(int32 index) override
	{
		if (index < 0 || static_cast<size_t>(index) >= m_usedCount) { return nullptr; }
		return &m_queues[static_cast<size_t>(index)];
	}
	IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id, int32& index) override
	{
		for (size_t i = 0; i < m_usedCount; ++i)
		{
			if (m_queues[i].getParameterId() == id)
			{
				index = static_cast<int32>(i);
				return &m_queues[i];
			}
		}
		if (m_usedCount >= m_queues.size())
		{
			return nullptr;
		}
		index = static_cast<int32>(m_usedCount);
		auto& q = m_queues[m_usedCount++];
		q.reset(id);
		return &q;
	}

private:
	std::vector<HostParamValueQueue> m_queues;
	size_t m_usedCount = 0;
};

} // namespace

// ---------------------------------------------------------------------------
// Vst3ParamInfo flag helpers
// ---------------------------------------------------------------------------
bool Vst3ParamInfo::canAutomate() const
{
	return (flags & ParameterInfo::kCanAutomate) != 0;
}

bool Vst3ParamInfo::isReadOnly() const
{
	return (flags & ParameterInfo::kIsReadOnly) != 0;
}

bool Vst3ParamInfo::isHidden() const
{
	return (flags & ParameterInfo::kIsHidden) != 0;
}

bool Vst3ParamInfo::isBypass() const
{
	return (flags & ParameterInfo::kIsBypass) != 0;
}

bool Vst3ParamInfo::isList() const
{
	return (flags & ParameterInfo::kIsList) != 0;
}

bool Vst3ParamInfo::isProgramChange() const
{
	return (flags & ParameterInfo::kIsProgramChange) != 0;
}

// ---------------------------------------------------------------------------
// Vst3PluginInstance::Impl
// ---------------------------------------------------------------------------
struct Vst3PluginInstance::Impl
{
	HostRunLoop* runLoop = nullptr;
	HostApplication* hostApp = nullptr;
	HostComponentHandler* handler = nullptr;
	HostEventList inEvents;
	HostEventList outEvents;
	HostParameterChanges inParamChanges;
	HostParameterChanges outParamChanges;

	Impl(Vst3PluginInstance* owner)
		: runLoop(new HostRunLoop())
		, hostApp(new HostApplication(runLoop))
		, handler(new HostComponentHandler(owner))
	{
	}

	~Impl()
	{
		if (handler)
		{
			handler->detachOwner();
			handler->release();
			handler = nullptr;
		}
		if (hostApp)
		{
			hostApp->release();
			hostApp = nullptr;
		}
		if (runLoop)
		{
			runLoop->clearAll();
			runLoop->release();
			runLoop = nullptr;
		}
	}
};

// ---------------------------------------------------------------------------
// Vst3PluginInstance::GuiHost (open editor state)
// ---------------------------------------------------------------------------
struct Vst3PluginInstance::GuiHost
{
	IPlugView* view = nullptr;
	HostPlugFrame* frame = nullptr;
	QPointer<QWidget> container;           //!< Embed parent (owned by the plugin view widget)
	QPointer<Vst3EditorWindow> window;     //!< Host-owned floating Qt window (X11 QPA)
	bool open = false;
	bool floating = false;
	bool canResize = false;
	bool inResize = false;
	uint32_t width = 0;
	uint32_t height = 0;

#ifdef OPENLOOPS_HAS_X11_HEADERS
	Display* x11Display = nullptr;         //!< Own XWayland connection (Wayland QPA)
	Window x11Window = 0;
	Atom wmProtocolsAtom = 0;
	Atom wmDeleteAtom = 0;
	QSocketNotifier* x11Notifier = nullptr;
#endif

	//! Resize host-side windows only (the caller notifies the view via onSize when needed)
	void applyHostSize(uint32_t w, uint32_t h)
	{
		width = w;
		height = h;
		const int iw = static_cast<int>(w);
		const int ih = static_cast<int>(h);
		if (container) { container->setFixedSize(iw, ih); }
		if (window)
		{
			if (canResize) { window->resize(iw, ih); }
			else { window->setFixedSize(iw, ih); }
		}
#ifdef OPENLOOPS_HAS_X11_HEADERS
		const auto& x11 = detail::X11Api::inst();
		if (x11Display && x11Window != 0 && x11.loaded())
		{
			x11.resizeWindow(x11Display, x11Window, w, h);
			x11.flush(x11Display);
		}
#endif
	}

	void destroyWindows()
	{
		if (window)
		{
			window->onCloseRequested = nullptr;
			window->onResized = nullptr;
			window->hide();
			retireQObject(window.data());
			window.clear();
		}
		container.clear();
#ifdef OPENLOOPS_HAS_X11_HEADERS
		if (x11Notifier)
		{
			x11Notifier->setEnabled(false);
			retireQObject(x11Notifier);
			x11Notifier = nullptr;
		}
		const auto& x11 = detail::X11Api::inst();
		if (x11Display && x11.loaded())
		{
			if (x11Window != 0) { x11.destroyWindow(x11Display, x11Window); }
			if (x11.sync) { x11.sync(x11Display, 0); }
			else { x11.flush(x11Display); }
			x11.closeDisplay(x11Display);
		}
		x11Display = nullptr;
		x11Window = 0;
		wmProtocolsAtom = 0;
		wmDeleteAtom = 0;
#endif
	}
};

// ---------------------------------------------------------------------------
// Vst3PluginInstance lifecycle
// ---------------------------------------------------------------------------
Vst3PluginInstance::Vst3PluginInstance(
	std::shared_ptr<Vst3LibraryHandle> library,
	const Vst3PluginInfo& info)
	: m_library(std::move(library))
	, m_pluginId(info.id)
	, m_pluginName(info.name)
	, m_pluginVendor(info.vendor)
	, m_isInstrument(info.isInstrument())
	, m_impl(std::make_unique<Impl>(this))
{
	m_bundlePath = info.bundlePath;
	if (!m_library || !m_library->factory || m_pluginId.size() != 32)
	{
		return;
	}

	FUID fuid;
	if (!fuid.fromString(m_pluginId.c_str()))
	{
		return;
	}
	TUID cid{};
	fuid.toTUID(cid);

	if (m_library->factory->createInstance(cid, IComponent::iid, reinterpret_cast<void**>(&m_component)) != kResultOk
		|| !m_component)
	{
		return;
	}

	if (m_component->initialize(static_cast<IHostApplication*>(m_impl->hostApp)) != kResultOk)
	{
		m_component->release();
		m_component = nullptr;
		return;
	}

	if (m_component->queryInterface(IAudioProcessor::iid, reinterpret_cast<void**>(&m_processor)) != kResultOk
		|| !m_processor)
	{
		m_component->terminate();
		m_component->release();
		m_component = nullptr;
		return;
	}

	// Single-component check (combined Processor + EditController)
	if (m_component->queryInterface(IEditController::iid, reinterpret_cast<void**>(&m_controller)) == kResultOk
		&& m_controller)
	{
		m_singleComponent = true;
	}
	else
	{
		// Split processor / edit controller
		TUID controllerCid{};
		if (m_component->getControllerClassId(controllerCid) == kResultOk)
		{
			if (m_library->factory->createInstance(
					controllerCid, IEditController::iid, reinterpret_cast<void**>(&m_controller)) == kResultOk
				&& m_controller)
			{
				if (m_controller->initialize(static_cast<IHostApplication*>(m_impl->hostApp)) != kResultOk)
				{
					m_controller->release();
					m_controller = nullptr;
				}
			}
		}
	}

	if (m_controller)
	{
		m_controller->setComponentHandler(static_cast<IComponentHandler*>(m_impl->handler));

		if (!m_singleComponent)
		{
			// Connect IConnectionPoint in both directions for split components
			m_component->queryInterface(IConnectionPoint::iid, reinterpret_cast<void**>(&m_compConn));
			m_controller->queryInterface(IConnectionPoint::iid, reinterpret_cast<void**>(&m_ctrlConn));
			if (m_compConn && m_ctrlConn)
			{
				m_compConn->connect(m_ctrlConn);
				m_ctrlConn->connect(m_compConn);
			}

			// Sync initial component state to the split edit controller
			auto* initStream = new HostMemoryStream();
			if (m_component->getState(initStream) == kResultOk && !initStream->bytes().empty())
			{
				initStream->seek(0, IBStream::kIBSeekSet, nullptr);
				m_controller->setComponentState(initStream);
			}
			initStream->release();
		}

		buildMidiMappingCache();
	}

	setupBuses();
	m_pendingEvents.reserve(128);
	m_pendingParams.reserve(128);
	m_rtEventsScratch.reserve(128);
	m_rtParamsScratch.reserve(128);

	m_valid = true;
}

Vst3PluginInstance::~Vst3PluginInstance()
{
	m_alive->store(false, std::memory_order_release);

	// 1. Editor first: IPlugView::removed() must run while the controller and the
	//    host windows are still alive. Notify the view so it can reset its UI state.
	const bool guiWasOpen = isGuiOpen();
	closeGui();
	if (guiWasOpen && m_guiClosedCb) { m_guiClosedCb(); }
	m_guiClosedCb = nullptr;
	m_guiResizeCb = nullptr;

	// 2. No run-loop callbacks may reach plugin handlers once teardown starts
	if (m_impl && m_impl->runLoop) { m_impl->runLoop->clearAll(); }

	if (m_impl && m_impl->handler)
	{
		m_impl->handler->detachOwner();
	}
	deactivate();

	if (m_compConn && m_ctrlConn)
	{
		m_compConn->disconnect(m_ctrlConn);
		m_ctrlConn->disconnect(m_compConn);
	}
	if (m_ctrlConn) { m_ctrlConn->release(); m_ctrlConn = nullptr; }
	if (m_compConn) { m_compConn->release(); m_compConn = nullptr; }

	if (m_controller)
	{
		m_controller->setComponentHandler(nullptr);
		if (!m_singleComponent)
		{
			m_controller->terminate();
		}
		m_controller->release();
		m_controller = nullptr;
	}

	if (m_processor)
	{
		m_processor->release();
		m_processor = nullptr;
	}

	if (m_component)
	{
		m_component->terminate();
		m_component->release();
		m_component = nullptr;
	}

	m_valid = false;
}

void Vst3PluginInstance::setupBuses()
{
	if (!m_component || !m_processor) { return; }

	m_numAudioInputs = m_component->getBusCount(kAudio, kInput);
	m_numAudioOutputs = m_component->getBusCount(kAudio, kOutput);
	const int32 eventInputs = m_component->getBusCount(kEvent, kInput);

	m_numInputChannels = 0;
	m_numOutputChannels = 0;

	if (m_numAudioInputs > 0)
	{
		BusInfo busInfo{};
		if (m_component->getBusInfo(kAudio, kInput, 0, busInfo) == kResultOk)
		{
			m_numInputChannels = std::max<int32>(0, busInfo.channelCount);
		}
	}
	if (m_numAudioOutputs > 0)
	{
		BusInfo busInfo{};
		if (m_component->getBusInfo(kAudio, kOutput, 0, busInfo) == kResultOk)
		{
			m_numOutputChannels = std::max<int32>(0, busInfo.channelCount);
		}
	}

	// Negotiate stereo speaker arrangements for main buses where applicable
	std::vector<SpeakerArrangement> inArr;
	std::vector<SpeakerArrangement> outArr;
	if (m_numAudioInputs > 0)
	{
		inArr.assign(static_cast<size_t>(m_numAudioInputs), SpeakerArr::kStereo);
		if (m_numInputChannels == 1) { inArr[0] = SpeakerArr::kMono; }
	}
	if (m_numAudioOutputs > 0)
	{
		outArr.assign(static_cast<size_t>(m_numAudioOutputs), SpeakerArr::kStereo);
		if (m_numOutputChannels == 1) { outArr[0] = SpeakerArr::kMono; }
	}
	if (!inArr.empty() || !outArr.empty())
	{
		m_processor->setBusArrangements(
			inArr.empty() ? nullptr : inArr.data(), static_cast<int32>(inArr.size()),
			outArr.empty() ? nullptr : outArr.data(), static_cast<int32>(outArr.size()));
	}

	// Re-query channel counts after arrangement negotiation
	if (m_numAudioInputs > 0)
	{
		BusInfo busInfo{};
		if (m_component->getBusInfo(kAudio, kInput, 0, busInfo) == kResultOk)
		{
			m_numInputChannels = std::max<int32>(0, busInfo.channelCount);
		}
		m_component->activateBus(kAudio, kInput, 0, true);
		for (int32 b = 1; b < m_numAudioInputs; ++b)
		{
			m_component->activateBus(kAudio, kInput, b, false);
		}
	}
	if (m_numAudioOutputs > 0)
	{
		BusInfo busInfo{};
		if (m_component->getBusInfo(kAudio, kOutput, 0, busInfo) == kResultOk)
		{
			m_numOutputChannels = std::max<int32>(0, busInfo.channelCount);
		}
		m_component->activateBus(kAudio, kOutput, 0, true);
		for (int32 b = 1; b < m_numAudioOutputs; ++b)
		{
			m_component->activateBus(kAudio, kOutput, b, false);
		}
	}
	for (int32 b = 0; b < eventInputs; ++b)
	{
		m_component->activateBus(kEvent, kInput, b, b == 0);
	}
}

void Vst3PluginInstance::buildMidiMappingCache()
{
	m_midiCcMap.clear();
	if (!m_controller) { return; }

	IMidiMapping* mapping = nullptr;
	if (m_controller->queryInterface(IMidiMapping::iid, reinterpret_cast<void**>(&mapping)) != kResultOk
		|| !mapping)
	{
		return;
	}

	// Cache bus 0, channels 0..15, CC 0..127 + kAfterTouch(128) + kPitchBend(129)
	for (int16 ch = 0; ch < 16; ++ch)
	{
		for (int16 cc = 0; cc < kCountCtrlNumber; ++cc)
		{
			ParamID paramId = kNoParamId;
			if (mapping->getMidiControllerAssignment(0, ch, cc, paramId) == kResultOk
				&& paramId != kNoParamId)
			{
				const uint16_t key = static_cast<uint16_t>((static_cast<uint16_t>(ch) << 8) | static_cast<uint16_t>(cc & 0xFF));
				m_midiCcMap[key] = paramId;
			}
		}
	}

	mapping->release();
}

bool Vst3PluginInstance::lookupMidiMapping(int16_t channel, int16_t cc, ParamID& outId) const
{
	if (m_midiCcMap.empty()) { return false; }
	const uint16_t ch = static_cast<uint16_t>(std::clamp<int16_t>(channel, 0, 15));
	const uint16_t key = static_cast<uint16_t>((ch << 8) | static_cast<uint16_t>(cc & 0xFF));
	if (auto it = m_midiCcMap.find(key); it != m_midiCcMap.end())
	{
		outId = it->second;
		return true;
	}
	// Fall back to channel 0 mapping if plugin only maps channel 0
	if (ch != 0)
	{
		const uint16_t key0 = static_cast<uint16_t>(cc & 0xFF);
		if (auto it = m_midiCcMap.find(key0); it != m_midiCcMap.end())
		{
			outId = it->second;
			return true;
		}
	}
	return false;
}

bool Vst3PluginInstance::activate(double sampleRate, uint32_t maxFrames)
{
	if (!m_valid || !m_component || !m_processor) { return false; }

	deactivate();

	m_sampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
	m_maxFrames = std::max<uint32_t>(maxFrames, 1024u);
	m_pendingEvents.reserve(512);
	m_pendingParams.reserve(512);
	m_rtEventsScratch.reserve(512);
	m_rtParamsScratch.reserve(512);
	m_pendingOutParams.reserve(512);

	ProcessSetup setup{};
	setup.processMode = kRealtime;
	setup.symbolicSampleSize = kSample32;
	setup.maxSamplesPerBlock = static_cast<int32>(m_maxFrames);
	setup.sampleRate = m_sampleRate;

	if (m_processor->setupProcessing(setup) != kResultOk)
	{
		return false;
	}

	if (m_component->setActive(true) != kResultOk)
	{
		return false;
	}

	m_inL.assign(m_maxFrames, 0.0f);
	m_inR.assign(m_maxFrames, 0.0f);
	m_outL.assign(m_maxFrames, 0.0f);
	m_outR.assign(m_maxFrames, 0.0f);

	// Support plugins whose main bus has > 2 channels without out-of-bounds access
	const int32 extraIn = std::max<int32>(0, m_numInputChannels - 2);
	const int32 extraOut = std::max<int32>(0, m_numOutputChannels - 2);
	m_extraInChannels.assign(static_cast<size_t>(extraIn), std::vector<float>(m_maxFrames, 0.0f));
	m_extraOutChannels.assign(static_cast<size_t>(extraOut), std::vector<float>(m_maxFrames, 0.0f));

	m_inPtrs.clear();
	if (m_numInputChannels >= 1) { m_inPtrs.push_back(m_inL.data()); }
	if (m_numInputChannels >= 2) { m_inPtrs.push_back(m_inR.data()); }
	for (auto& buf : m_extraInChannels) { m_inPtrs.push_back(buf.data()); }

	m_outPtrs.clear();
	if (m_numOutputChannels >= 1) { m_outPtrs.push_back(m_outL.data()); }
	if (m_numOutputChannels >= 2) { m_outPtrs.push_back(m_outR.data()); }
	for (auto& buf : m_extraOutChannels) { m_outPtrs.push_back(buf.data()); }

	m_active = true;
	m_processing = false;
	return true;
}

void Vst3PluginInstance::deactivate()
{
	if (!m_component || !m_processor) { return; }
	if (m_processing)
	{
		m_processor->setProcessing(false);
		m_processing = false;
	}
	if (m_active)
	{
		m_component->setActive(false);
		m_active = false;
	}
}

uint32_t Vst3PluginInstance::latencySamples() const
{
	if (!m_valid || !m_processor) { return 0; }
	return static_cast<uint32_t>(m_processor->getLatencySamples());
}

std::vector<Vst3ParamInfo> Vst3PluginInstance::queryParams() const
{
	std::vector<Vst3ParamInfo> result;
	if (!m_valid || !m_controller) { return result; }

	const int32 count = m_controller->getParameterCount();
	if (count <= 0) { return result; }
	result.reserve(static_cast<size_t>(count));

	for (int32 i = 0; i < count; ++i)
	{
		ParameterInfo pi{};
		if (m_controller->getParameterInfo(i, pi) != kResultOk) { continue; }

		Vst3ParamInfo info;
		info.id = pi.id;
		info.name = tcharToUtf8(pi.title, 128);
		info.shortTitle = tcharToUtf8(pi.shortTitle, 128);
		info.units = tcharToUtf8(pi.units, 128);
		info.defaultValue = std::clamp(pi.defaultNormalizedValue, 0.0, 1.0);
		info.stepCount = pi.stepCount;
		info.flags = pi.flags;
		info.unitId = pi.unitId;
		result.push_back(std::move(info));
	}
	return result;
}

bool Vst3PluginInstance::getParamNormalized(ParamID id, double& outNorm) const
{
	if (!m_valid || !m_controller) { return false; }
	outNorm = std::clamp(m_controller->getParamNormalized(id), 0.0, 1.0);
	return true;
}

bool Vst3PluginInstance::setParamNormalized(ParamID id, double normValue, int32_t sampleOffset)
{
	if (!m_valid) { return false; }
	const double clamped = std::clamp(normValue, 0.0, 1.0);
	if (m_controller && (!QCoreApplication::instance()
		|| QThread::currentThread() == QCoreApplication::instance()->thread()))
	{
		m_controller->setParamNormalized(id, clamped);
	}
	std::lock_guard<std::mutex> lock(m_queueMutex);
	m_pendingParams.push_back(PendingParamPoint{id, clamped, std::max<int32_t>(0, sampleOffset)});
	return true;
}

std::string Vst3PluginInstance::formatParamValue(ParamID id, double normValue) const
{
	if (!m_valid || !m_controller) { return {}; }
	String128 str{};
	if (m_controller->getParamStringByValue(id, std::clamp(normValue, 0.0, 1.0), str) == kResultOk)
	{
		return tcharToUtf8(str, 128);
	}
	return {};
}

void Vst3PluginInstance::pushNoteOn(int16_t channel, int16_t pitch, float velocity, int32_t noteId, int32_t sampleOffset)
{
	std::lock_guard<std::mutex> lock(m_queueMutex);
	m_pendingEvents.push_back(PendingNoteEvent{
		PendingNoteEvent::Kind::NoteOn,
		std::max<int32_t>(0, sampleOffset),
		channel,
		pitch,
		std::clamp(velocity, 0.0f, 1.0f),
		noteId
	});
}

void Vst3PluginInstance::pushNoteOff(int16_t channel, int16_t pitch, float velocity, int32_t noteId, int32_t sampleOffset)
{
	std::lock_guard<std::mutex> lock(m_queueMutex);
	m_pendingEvents.push_back(PendingNoteEvent{
		PendingNoteEvent::Kind::NoteOff,
		std::max<int32_t>(0, sampleOffset),
		channel,
		pitch,
		std::clamp(velocity, 0.0f, 1.0f),
		noteId
	});
}

void Vst3PluginInstance::pushPolyPressure(int16_t channel, int16_t pitch, float pressure, int32_t noteId, int32_t sampleOffset)
{
	std::lock_guard<std::mutex> lock(m_queueMutex);
	m_pendingEvents.push_back(PendingNoteEvent{
		PendingNoteEvent::Kind::PolyPressure,
		std::max<int32_t>(0, sampleOffset),
		channel,
		pitch,
		std::clamp(pressure, 0.0f, 1.0f),
		noteId
	});
}

void Vst3PluginInstance::pushMidiCc(int16_t channel, int16_t ccNumber, double normalizedValue, int32_t sampleOffset)
{
	ParamID paramId = kNoParamId;
	if (!lookupMidiMapping(channel, ccNumber, paramId)) { return; }
	std::lock_guard<std::mutex> lock(m_queueMutex);
	m_pendingParams.push_back(PendingParamPoint{
		paramId,
		std::clamp(normalizedValue, 0.0, 1.0),
		std::max<int32_t>(0, sampleOffset)
	});
}

void Vst3PluginInstance::pushPitchBend(int16_t channel, double normalizedValue, int32_t sampleOffset)
{
	pushMidiCc(channel, kPitchBend, normalizedValue, sampleOffset);
}

void Vst3PluginInstance::pushChannelPressure(int16_t channel, double normalizedValue, int32_t sampleOffset)
{
	pushMidiCc(channel, kAfterTouch, normalizedValue, sampleOffset);
}

void Vst3PluginInstance::process(
	const SampleFrame* inBuf,
	SampleFrame* outBuf,
	uint32_t frames,
	const Vst3TransportInfo& transport)
{
	if (!outBuf || frames == 0) { return; }

	if (!m_valid || !m_active || !m_processor)
	{
		for (uint32_t i = 0; i < frames; ++i)
		{
			outBuf[i][0] = 0.0f;
			outBuf[i][1] = 0.0f;
		}
		return;
	}

	if (!m_processing)
	{
		m_processor->setProcessing(true);
		m_processing = true;
	}

	const uint32_t clampedFrames = std::min(frames, m_maxFrames);

	// Deinterleave stereo input (or silence for instruments)
	if (m_numInputChannels > 0)
	{
		if (inBuf)
		{
			for (uint32_t i = 0; i < clampedFrames; ++i)
			{
				m_inL[i] = inBuf[i][0];
				m_inR[i] = inBuf[i][1];
			}
		}
		else
		{
			std::fill_n(m_inL.data(), clampedFrames, 0.0f);
			std::fill_n(m_inR.data(), clampedFrames, 0.0f);
		}
		for (auto& extra : m_extraInChannels)
		{
			std::fill_n(extra.data(), clampedFrames, 0.0f);
		}
	}

	std::fill_n(m_outL.data(), clampedFrames, 0.0f);
	std::fill_n(m_outR.data(), clampedFrames, 0.0f);
	for (auto& extra : m_extraOutChannels)
	{
		std::fill_n(extra.data(), clampedFrames, 0.0f);
	}

	disableDenormals();

	// Drain staged events & parameter points without blocking the RT audio thread
	m_rtEventsScratch.clear();
	m_rtParamsScratch.clear();
	if (std::unique_lock<std::mutex> lock(m_queueMutex, std::try_to_lock); lock.owns_lock())
	{
		m_rtEventsScratch.swap(m_pendingEvents);
		m_rtParamsScratch.swap(m_pendingParams);
	}

	m_impl->inEvents.clear();
	m_impl->outEvents.clear();
	for (const auto& ev : m_rtEventsScratch)
	{
		Event vstEv{};
		vstEv.busIndex = 0;
		vstEv.sampleOffset = std::clamp<int32>(ev.sampleOffset, 0, static_cast<int32>(clampedFrames - 1));
		vstEv.ppqPosition = transport.projectTimeMusic;
		vstEv.flags = Event::kIsLive;

		switch (ev.kind)
		{
		case PendingNoteEvent::Kind::NoteOn:
			vstEv.type = Event::kNoteOnEvent;
			vstEv.noteOn.channel = ev.channel;
			vstEv.noteOn.pitch = ev.pitch;
			vstEv.noteOn.tuning = 0.0f;
			vstEv.noteOn.velocity = ev.value;
			vstEv.noteOn.length = 0;
			vstEv.noteOn.noteId = ev.noteId;
			break;
		case PendingNoteEvent::Kind::NoteOff:
			vstEv.type = Event::kNoteOffEvent;
			vstEv.noteOff.channel = ev.channel;
			vstEv.noteOff.pitch = ev.pitch;
			vstEv.noteOff.velocity = ev.value;
			vstEv.noteOff.noteId = ev.noteId;
			vstEv.noteOff.tuning = 0.0f;
			break;
		case PendingNoteEvent::Kind::PolyPressure:
			vstEv.type = Event::kPolyPressureEvent;
			vstEv.polyPressure.channel = ev.channel;
			vstEv.polyPressure.pitch = ev.pitch;
			vstEv.polyPressure.pressure = ev.value;
			vstEv.polyPressure.noteId = ev.noteId;
			break;
		}
		m_impl->inEvents.addEvent(vstEv);
	}

	m_impl->inParamChanges.clear();
	m_impl->outParamChanges.clear();
	for (const auto& pt : m_rtParamsScratch)
	{
		int32 qIdx = 0;
		if (auto* q = m_impl->inParamChanges.addParameterData(pt.id, qIdx))
		{
			int32 pIdx = 0;
			const int32 offset = std::clamp<int32>(pt.sampleOffset, 0, static_cast<int32>(clampedFrames - 1));
			q->addPoint(offset, pt.value, pIdx);
		}
	}

	AudioBusBuffers inBus{};
	inBus.numChannels = m_numInputChannels;
	inBus.silenceFlags = inBuf ? 0 : ((m_numInputChannels > 0) ? ((1ULL << std::min<int32>(m_numInputChannels, 63)) - 1ULL) : 0ULL);
	inBus.channelBuffers32 = m_inPtrs.empty() ? nullptr : m_inPtrs.data();

	AudioBusBuffers outBus{};
	outBus.numChannels = m_numOutputChannels;
	outBus.silenceFlags = 0;
	outBus.channelBuffers32 = m_outPtrs.empty() ? nullptr : m_outPtrs.data();

	ProcessContext ctx{};
	ctx.state = ProcessContext::kTempoValid
		| ProcessContext::kTimeSigValid
		| ProcessContext::kProjectTimeMusicValid
		| ProcessContext::kBarPositionValid;
	if (transport.playing) { ctx.state |= ProcessContext::kPlaying; }
	if (transport.cycleActive)
	{
		ctx.state |= ProcessContext::kCycleActive | ProcessContext::kCycleValid;
	}
	ctx.sampleRate = m_sampleRate;
	ctx.projectTimeSamples = transport.projectTimeSamples;
	ctx.tempo = transport.tempo > 0.0 ? transport.tempo : 120.0;
	ctx.timeSigNumerator = transport.timeSigNum > 0 ? transport.timeSigNum : 4;
	ctx.timeSigDenominator = transport.timeSigDen > 0 ? transport.timeSigDen : 4;
	ctx.projectTimeMusic = transport.projectTimeMusic;
	ctx.barPositionMusic = transport.barPositionMusic;
	ctx.cycleStartMusic = transport.cycleStartMusic;
	ctx.cycleEndMusic = transport.cycleEndMusic;

	ProcessData data{};
	data.processMode = kRealtime;
	data.symbolicSampleSize = kSample32;
	data.numSamples = static_cast<int32>(clampedFrames);
	data.numInputs = m_numAudioInputs > 0 ? 1 : 0;
	data.numOutputs = m_numAudioOutputs > 0 ? 1 : 0;
	data.inputs = m_numAudioInputs > 0 ? &inBus : nullptr;
	data.outputs = m_numAudioOutputs > 0 ? &outBus : nullptr;
	data.inputParameterChanges = &m_impl->inParamChanges;
	data.outputParameterChanges = &m_impl->outParamChanges;
	data.inputEvents = &m_impl->inEvents;
	data.outputEvents = &m_impl->outEvents;
	data.processContext = &ctx;

	m_processor->process(data);

	// Interleave output back to LMMS stereo SampleFrame buffer
	if (m_numOutputChannels >= 2)
	{
		for (uint32_t i = 0; i < clampedFrames; ++i)
		{
			outBuf[i][0] = std::isfinite(m_outL[i]) ? m_outL[i] : 0.0f;
			outBuf[i][1] = std::isfinite(m_outR[i]) ? m_outR[i] : 0.0f;
		}
	}
	else if (m_numOutputChannels == 1)
	{
		for (uint32_t i = 0; i < clampedFrames; ++i)
		{
			const float s = std::isfinite(m_outL[i]) ? m_outL[i] : 0.0f;
			outBuf[i][0] = s;
			outBuf[i][1] = s;
		}
	}
	else
	{
		for (uint32_t i = 0; i < clampedFrames; ++i)
		{
			outBuf[i][0] = 0.0f;
			outBuf[i][1] = 0.0f;
		}
	}

	for (uint32_t i = clampedFrames; i < frames; ++i)
	{
		outBuf[i][0] = 0.0f;
		outBuf[i][1] = 0.0f;
	}

	// Capture any plugin-originated output parameter changes without blocking or allocating on RT thread
	const int32 outParamCount = m_impl->outParamChanges.getParameterCount();
	if (outParamCount > 0)
	{
		if (std::unique_lock<std::mutex> lock(m_outParamMutex, std::try_to_lock); lock.owns_lock())
		{
			for (int32 i = 0; i < outParamCount; ++i)
			{
				if (m_pendingOutParams.size() >= m_pendingOutParams.capacity()) { break; }
				auto* q = m_impl->outParamChanges.getParameterData(i);
				if (!q || q->getPointCount() <= 0) { continue; }
				int32 offset = 0;
				ParamValue val = 0.0;
				if (q->getPoint(q->getPointCount() - 1, offset, val) == kResultOk)
				{
					m_pendingOutParams.push_back(PendingParamPoint{q->getParameterId(), val, offset});
				}
			}
		}
	}
}

bool Vst3PluginInstance::saveState(std::vector<uint8_t>& compStateOut, std::vector<uint8_t>& ctrlStateOut) const
{
	compStateOut.clear();
	ctrlStateOut.clear();
	if (!m_valid || !m_component) { return false; }

	auto* compStream = new HostMemoryStream();
	const tresult compRes = m_component->getState(compStream);
	if (compRes == kResultOk)
	{
		compStateOut = compStream->bytes();
	}
	compStream->release();

	if (m_controller && !m_singleComponent)
	{
		auto* ctrlStream = new HostMemoryStream();
		if (m_controller->getState(ctrlStream) == kResultOk)
		{
			ctrlStateOut = ctrlStream->bytes();
		}
		ctrlStream->release();
	}

	return compRes == kResultOk;
}

bool Vst3PluginInstance::loadState(std::span<const uint8_t> compStateIn, std::span<const uint8_t> ctrlStateIn)
{
	if (!m_valid || !m_component) { return false; }

	bool ok = true;
	if (!compStateIn.empty())
	{
		auto* compStream = new HostMemoryStream(compStateIn);
		ok = (m_component->setState(compStream) == kResultOk);
		if (m_controller)
		{
			compStream->seek(0, IBStream::kIBSeekSet, nullptr);
			m_controller->setComponentState(compStream);
		}
		compStream->release();
	}

	if (m_controller && !m_singleComponent && !ctrlStateIn.empty())
	{
		auto* ctrlStream = new HostMemoryStream(ctrlStateIn);
		m_controller->setState(ctrlStream);
		ctrlStream->release();
	}

	return ok;
}

void Vst3PluginInstance::setParamChangedCallback(ParamChangedCallback cb)
{
	std::lock_guard<std::mutex> lock(m_cbMutex);
	m_paramChangedCb = std::move(cb);
}

void Vst3PluginInstance::setParamEditStateCallback(ParamEditStateCallback cb)
{
	std::lock_guard<std::mutex> lock(m_cbMutex);
	m_paramEditStateCb = std::move(cb);
}

void Vst3PluginInstance::setParamRescanCallback(ParamRescanCallback cb)
{
	std::lock_guard<std::mutex> lock(m_cbMutex);
	m_paramRescanCb = std::move(cb);
}

void Vst3PluginInstance::notifyBeginEdit(ParamID id)
{
	ParamEditStateCallback cb;
	{
		std::lock_guard<std::mutex> lock(m_cbMutex);
		cb = m_paramEditStateCb;
	}
	if (cb) { cb(id, true); }
}

void Vst3PluginInstance::notifyPerformEdit(ParamID id, double valueNormalized)
{
	const double clamped = std::clamp(valueNormalized, 0.0, 1.0);
	// Forward edit immediately to the audio processor queue so live tweaks are audible
	{
		std::lock_guard<std::mutex> lock(m_queueMutex);
		m_pendingParams.push_back(PendingParamPoint{id, clamped, 0});
	}

	ParamChangedCallback cb;
	{
		std::lock_guard<std::mutex> lock(m_cbMutex);
		cb = m_paramChangedCb;
	}
	if (cb) { cb(id, clamped); }
}

void Vst3PluginInstance::notifyEndEdit(ParamID id)
{
	ParamEditStateCallback cb;
	{
		std::lock_guard<std::mutex> lock(m_cbMutex);
		cb = m_paramEditStateCb;
	}
	if (cb) { cb(id, false); }
}

void Vst3PluginInstance::notifyRestartComponent(int32_t flags)
{
	if ((flags & (kParamValuesChanged | kParamTitlesChanged)) != 0)
	{
		ParamRescanCallback cb;
		{
			std::lock_guard<std::mutex> lock(m_cbMutex);
			cb = m_paramRescanCb;
		}
		if (cb) { cb(); }
	}
}

void Vst3PluginInstance::flushOutputParamChanges()
{
	std::vector<PendingParamPoint> drained;
	{
		std::lock_guard<std::mutex> lock(m_outParamMutex);
		drained = m_pendingOutParams;
		m_pendingOutParams.clear();
		m_outParamFlushQueued.store(false, std::memory_order_release);
	}
	if (drained.empty()) { return; }

	ParamChangedCallback cb;
	{
		std::lock_guard<std::mutex> lock(m_cbMutex);
		cb = m_paramChangedCb;
	}

	for (const auto& pt : drained)
	{
		if (m_controller)
		{
			m_controller->setParamNormalized(pt.id, std::clamp(pt.value, 0.0, 1.0));
		}
		if (cb)
		{
			cb(pt.id, std::clamp(pt.value, 0.0, 1.0));
		}
	}
}

// ---------------------------------------------------------------------------
// Native editor (IPlugView) hosting
// ---------------------------------------------------------------------------
bool Vst3PluginInstance::hasGui() const
{
	if (m_hasGuiCache >= 0) { return m_hasGuiCache == 1; }
	if (!m_valid || !m_controller) { return false; }
	if (!onMainThread()) { return false; }

	bool supported = false;
	if (IPlugView* probe = m_controller->createView(ViewType::kEditor))
	{
		supported = probe->isPlatformTypeSupported(kPlatformTypeX11EmbedWindowID) == kResultTrue;
		probe->release();
	}
	m_hasGuiCache = supported ? 1 : 0;
	return supported;
}

bool Vst3PluginInstance::isEmbeddedGuiSupported() const
{
	// Under Wayland, QWidget::winId() is not an X11 window: editors go to an XWayland window
	return hasGui() && !detail::isWaylandPlatform();
}

bool Vst3PluginInstance::isGuiOpen() const
{
	return m_gui && m_gui->open;
}

bool Vst3PluginInstance::isGuiFloating() const
{
	return m_gui && m_gui->open && m_gui->floating;
}

bool Vst3PluginInstance::getGuiSize(uint32_t& width, uint32_t& height) const
{
	if (!m_gui || !m_gui->open) { return false; }
	width = m_gui->width;
	height = m_gui->height;
	return true;
}

void Vst3PluginInstance::setGuiClosedCallback(GuiClosedCallback cb)
{
	m_guiClosedCb = std::move(cb);
}

void Vst3PluginInstance::setGuiResizeCallback(GuiResizeCallback cb)
{
	m_guiResizeCb = std::move(cb);
}

size_t Vst3PluginInstance::runLoopRegistrationCount() const
{
	return (m_impl && m_impl->runLoop) ? m_impl->runLoop->registrationCount() : 0;
}

void Vst3PluginInstance::requestGuiCloseFromHost()
{
	// Deferred: never destroy windows from inside their own event handlers
	auto alive = m_alive;
	QTimer::singleShot(0, QCoreApplication::instance(), [this, alive]() {
		if (!alive->load(std::memory_order_acquire) || !isGuiOpen()) { return; }
		closeGui();
		if (m_guiClosedCb) { m_guiClosedCb(); }
	});
}

bool Vst3PluginInstance::openGui(QWidget* parentContainer)
{
	if (!m_valid || !m_controller) { return false; }
	if (isGuiOpen()) { return true; }
	if (!QGuiApplication::instance() || !onMainThread()) { return false; }

	const QString platform = QGuiApplication::platformName();
	const bool onWayland = detail::isWaylandPlatform();
	const bool onXcb = platform.contains(QStringLiteral("xcb"), Qt::CaseInsensitive);
	if (!onWayland && !onXcb && !qEnvironmentVariableIsSet("OPENLOOPS_VST3_ALLOW_OFFSCREEN_GUI"))
	{
		qDebug() << "VST3 GUI: unsupported Qt platform" << platform << "for" << QString::fromStdString(m_pluginName);
		return false;
	}

	IPlugView* view = m_controller->createView(ViewType::kEditor);
	if (!view) { return false; }
	if (view->isPlatformTypeSupported(kPlatformTypeX11EmbedWindowID) != kResultTrue)
	{
		view->release();
		return false;
	}

	m_gui = std::make_unique<GuiHost>();
	GuiHost& g = *m_gui;
	g.view = view;
	g.frame = new HostPlugFrame(this, m_impl ? m_impl->runLoop : nullptr);
	view->setFrame(g.frame);

	uint32_t w = 640;
	uint32_t h = 400;
	ViewRect rect{};
	if (view->getSize(&rect) == kResultOk && rect.getWidth() > 0 && rect.getHeight() > 0)
	{
		w = static_cast<uint32_t>(rect.getWidth());
		h = static_cast<uint32_t>(rect.getHeight());
	}
	g.canResize = view->canResize() == kResultTrue;
	g.width = w;
	g.height = h;

	const QString title = QString::fromStdString(m_pluginName.empty() ? m_pluginId : m_pluginName);
	void* parentHandle = nullptr;
	auto alive = m_alive;

	auto abortOpen = [this]() {
		if (!m_gui) { return; }
		m_gui->open = false;
		if (m_gui->view)
		{
			m_gui->view->setFrame(nullptr);
			m_gui->view->release();
			m_gui->view = nullptr;
		}
		if (m_gui->frame)
		{
			m_gui->frame->detachOwner();
			m_gui->frame->release();
			m_gui->frame = nullptr;
		}
		m_gui->destroyWindows();
		m_gui.reset();
	};

	if (onWayland)
	{
#ifdef OPENLOOPS_HAS_X11_HEADERS
		// Wayland QPA: host the X11 editor in our own XWayland top-level window
		const auto& x11 = detail::X11Api::inst();
		Display* dpy = x11.loaded() ? x11.openDisplay(nullptr) : nullptr;
		if (!dpy)
		{
			qWarning() << "VST3 GUI: XWayland display unavailable for" << title;
			abortOpen();
			return false;
		}
		const int screen = x11.defaultScreen(dpy);
		const Window root = x11.rootWindow(dpy, screen);
		const unsigned long black = x11.blackPixel(dpy, screen);
		const Window xwin = x11.createSimpleWindow(dpy, root, 0, 0, w, h, 0, black, black);
		if (xwin == 0)
		{
			x11.closeDisplay(dpy);
			abortOpen();
			return false;
		}
		const QByteArray titleUtf8 = title.toUtf8();
		if (x11.storeName) { x11.storeName(dpy, xwin, titleUtf8.constData()); }
		if (x11.internAtom && x11.setWMProtocols)
		{
			g.wmProtocolsAtom = x11.internAtom(dpy, "WM_PROTOCOLS", 0);
			g.wmDeleteAtom = x11.internAtom(dpy, "WM_DELETE_WINDOW", 0);
			if (g.wmDeleteAtom != 0) { x11.setWMProtocols(dpy, xwin, &g.wmDeleteAtom, 1); }
		}
		if (x11.selectInput) { x11.selectInput(dpy, xwin, StructureNotifyMask); }
		if (x11.mapRaised) { x11.mapRaised(dpy, xwin); }
		else { x11.mapWindow(dpy, xwin); }
		// Realize the window before the plugin's own X connection reparents into it
		if (x11.sync) { x11.sync(dpy, 0); }
		else { x11.flush(dpy); }

		g.x11Display = dpy;
		g.x11Window = xwin;
		g.x11Notifier = new QSocketNotifier(x11.connectionNumber(dpy), QSocketNotifier::Read);
		QObject::connect(g.x11Notifier, &QSocketNotifier::activated, g.x11Notifier, [this, alive]() {
			if (!alive->load(std::memory_order_acquire) || !m_gui || !m_gui->x11Display) { return; }
			const auto& api = detail::X11Api::inst();
			Display* d = m_gui->x11Display;
			while (api.pending(d) > 0)
			{
				XEvent ev{};
				api.nextEvent(d, &ev);
				if (ev.type == ClientMessage && ev.xclient.format == 32
					&& m_gui->wmProtocolsAtom != 0 && ev.xclient.message_type == m_gui->wmProtocolsAtom
					&& m_gui->wmDeleteAtom != 0 && static_cast<Atom>(ev.xclient.data.l[0]) == m_gui->wmDeleteAtom)
				{
					requestGuiCloseFromHost();
				}
				else if (ev.type == ConfigureNotify && ev.xconfigure.window == m_gui->x11Window
					&& m_gui->canResize && !m_gui->inResize && m_gui->view)
				{
					const auto nw = static_cast<uint32_t>(std::max(1, ev.xconfigure.width));
					const auto nh = static_cast<uint32_t>(std::max(1, ev.xconfigure.height));
					if (nw != m_gui->width || nh != m_gui->height)
					{
						ViewRect r(0, 0, static_cast<int32>(nw), static_cast<int32>(nh));
						m_gui->view->checkSizeConstraint(&r);
						m_gui->width = static_cast<uint32_t>(r.getWidth());
						m_gui->height = static_cast<uint32_t>(r.getHeight());
						m_gui->view->onSize(&r);
					}
				}
				else if (ev.type == DestroyNotify && ev.xdestroywindow.window == m_gui->x11Window)
				{
					requestGuiCloseFromHost();
				}
			}
		});
		parentHandle = reinterpret_cast<void*>(static_cast<uintptr_t>(xwin));
		g.floating = true;
#else
		qWarning() << "VST3 GUI: built without X11 headers; cannot host editors on Wayland";
		abortOpen();
		return false;
#endif
	}
	else if (parentContainer)
	{
		parentContainer->setAttribute(Qt::WA_NativeWindow, true);
		parentContainer->setFixedSize(static_cast<int>(w), static_cast<int>(h));
		g.container = parentContainer;
		parentHandle = reinterpret_cast<void*>(static_cast<uintptr_t>(parentContainer->winId()));
		g.floating = false;
	}
	else
	{
		auto* win = new Vst3EditorWindow();
		win->setWindowTitle(title);
		if (g.canResize) { win->resize(static_cast<int>(w), static_cast<int>(h)); }
		else { win->setFixedSize(static_cast<int>(w), static_cast<int>(h)); }
		win->onCloseRequested = [this, alive]() {
			if (alive->load(std::memory_order_acquire)) { requestGuiCloseFromHost(); }
		};
		win->onResized = [this, alive](int nwInt, int nhInt) {
			if (!alive->load(std::memory_order_acquire) || !m_gui || !m_gui->open || !m_gui->view) { return; }
			if (!m_gui->canResize || m_gui->inResize) { return; }
			const auto nw = static_cast<uint32_t>(std::max(1, nwInt));
			const auto nh = static_cast<uint32_t>(std::max(1, nhInt));
			if (nw == m_gui->width && nh == m_gui->height) { return; }
			ViewRect r(0, 0, static_cast<int32>(nw), static_cast<int32>(nh));
			m_gui->view->checkSizeConstraint(&r);
			m_gui->inResize = true;
			m_gui->width = static_cast<uint32_t>(r.getWidth());
			m_gui->height = static_cast<uint32_t>(r.getHeight());
			if ((m_gui->width != nw || m_gui->height != nh) && m_gui->window)
			{
				m_gui->window->resize(static_cast<int>(m_gui->width), static_cast<int>(m_gui->height));
			}
			m_gui->view->onSize(&r);
			m_gui->inResize = false;
		};
		win->show();
		g.window = win;
		parentHandle = reinterpret_cast<void*>(static_cast<uintptr_t>(win->winId()));
		g.floating = true;
	}

	if (!onWayland && onXcb)
	{
		// Commit Qt's XCB CreateWindow before the plugin's X connection reparents into it
		QGuiApplication::sync();
	}

	g.open = true; // resizeView() during attached() must already be honoured
	if (view->attached(parentHandle, kPlatformTypeX11EmbedWindowID) != kResultOk)
	{
		qWarning() << "VST3 GUI: IPlugView::attached() failed for" << title;
		abortOpen();
		return false;
	}

	// Some editors settle their real size only once attached
	if (m_gui && m_gui->view && m_gui->view->getSize(&rect) == kResultOk
		&& rect.getWidth() > 0 && rect.getHeight() > 0
		&& (static_cast<uint32_t>(rect.getWidth()) != m_gui->width
			|| static_cast<uint32_t>(rect.getHeight()) != m_gui->height))
	{
		m_gui->applyHostSize(static_cast<uint32_t>(rect.getWidth()), static_cast<uint32_t>(rect.getHeight()));
		if (m_guiResizeCb) { m_guiResizeCb(m_gui->width, m_gui->height); }
	}

	qDebug() << "VST3 GUI opened:" << title << (m_gui && m_gui->floating ? "floating" : "embedded")
			 << (m_gui ? m_gui->width : 0) << "x" << (m_gui ? m_gui->height : 0);
	return isGuiOpen();
}

void Vst3PluginInstance::closeGui()
{
	if (!m_gui) { return; }
	// Detach state first so re-entrant calls (e.g. from removed()) are no-ops
	std::unique_ptr<GuiHost> g = std::move(m_gui);
	const bool wasOpen = g->open;
	g->open = false;
	if (g->view)
	{
		if (wasOpen) { g->view->removed(); }
		g->view->setFrame(nullptr);
		g->view->release();
		g->view = nullptr;
	}
	if (g->frame)
	{
		g->frame->detachOwner();
		g->frame->release();
		g->frame = nullptr;
	}
	// Host windows die only after the plugin has detached from them
	g->destroyWindows();
}

bool Vst3PluginInstance::handleViewResizeRequest(int32_t width, int32_t height)
{
	if (!m_gui || !m_gui->open || !m_gui->view) { return false; }
	if (width <= 0 || height <= 0 || width > 16384 || height > 16384) { return false; }
	if (m_gui->inResize) { return false; }

	m_gui->inResize = true;
	m_gui->applyHostSize(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
	ViewRect r(0, 0, width, height);
	m_gui->view->onSize(&r);
	if (m_gui) { m_gui->inResize = false; }

	if (m_guiResizeCb) { m_guiResizeCb(static_cast<uint32_t>(width), static_cast<uint32_t>(height)); }
	return true;
}

// ---------------------------------------------------------------------------
// Factory programs
// ---------------------------------------------------------------------------
std::vector<Vst3ProgramList> Vst3PluginInstance::programLists() const
{
	std::vector<Vst3ProgramList> out;
	if (!m_valid || !m_controller) { return out; }

	const auto params = queryParams();
	auto findProgramParam = [&params](UnitID unit, int32 programCount, ParamID& outId) {
		for (const auto& p : params)
		{
			if (p.isProgramChange() && p.unitId == unit) { outId = p.id; return true; }
		}
		for (const auto& p : params)
		{
			if (p.isProgramChange() && (programCount <= 1 || p.stepCount + 1 == programCount))
			{
				outId = p.id;
				return true;
			}
		}
		return false;
	};

	IUnitInfo* unitInfo = nullptr;
	if (m_controller->queryInterface(IUnitInfo::iid, reinterpret_cast<void**>(&unitInfo)) == kResultOk && unitInfo)
	{
		const int32 listCount = unitInfo->getProgramListCount();
		for (int32 i = 0; i < listCount; ++i)
		{
			ProgramListInfo pli{};
			if (unitInfo->getProgramListInfo(i, pli) != kResultOk || pli.programCount <= 0) { continue; }

			Vst3ProgramList list;
			list.id = pli.id;
			list.name = tcharToUtf8(pli.name, 128);
			list.programNames.reserve(static_cast<size_t>(pli.programCount));
			for (int32 p = 0; p < pli.programCount; ++p)
			{
				String128 name{};
				std::string programName;
				if (unitInfo->getProgramName(pli.id, p, name) == kResultOk) { programName = tcharToUtf8(name, 128); }
				if (programName.empty()) { programName = "Program " + std::to_string(p + 1); }
				list.programNames.push_back(std::move(programName));
			}

			UnitID unit = kRootUnitId;
			const int32 unitCount = unitInfo->getUnitCount();
			for (int32 u = 0; u < unitCount; ++u)
			{
				UnitInfo ui{};
				if (unitInfo->getUnitInfo(u, ui) == kResultOk && ui.programListId == pli.id)
				{
					unit = ui.id;
					break;
				}
			}
			ParamID pid = 0;
			list.hasProgramParam = findProgramParam(unit, pli.programCount, pid);
			list.programParamId = pid;
			out.push_back(std::move(list));
		}
		unitInfo->release();
	}

	if (out.empty())
	{
		// No IUnitInfo program lists: synthesize lists from stepped program-change params
		int32_t syntheticId = -1000;
		for (const auto& p : params)
		{
			if (!p.isProgramChange() || p.stepCount <= 0 || p.stepCount > 4096) { continue; }
			Vst3ProgramList list;
			list.id = syntheticId--;
			list.name = p.name;
			list.programParamId = p.id;
			list.hasProgramParam = true;
			for (int32_t s = 0; s <= p.stepCount; ++s)
			{
				std::string programName = formatParamValue(p.id, static_cast<double>(s) / p.stepCount);
				if (programName.empty()) { programName = "Program " + std::to_string(s + 1); }
				list.programNames.push_back(std::move(programName));
			}
			out.push_back(std::move(list));
		}
	}
	return out;
}

bool Vst3PluginInstance::selectProgram(int32_t listId, int32_t programIndex)
{
	if (!m_valid || !m_controller || programIndex < 0) { return false; }
	const auto lists = programLists();
	const auto it = std::find_if(lists.begin(), lists.end(),
		[listId](const Vst3ProgramList& l) { return l.id == listId; });
	if (it == lists.end() || !it->hasProgramParam
		|| static_cast<size_t>(programIndex) >= it->programNames.size())
	{
		return false;
	}

	int32_t steps = static_cast<int32_t>(it->programNames.size()) - 1;
	for (const auto& p : queryParams())
	{
		if (p.id == it->programParamId && p.stepCount > 0) { steps = p.stepCount; break; }
	}
	const double norm = steps > 0 ? std::clamp(static_cast<double>(programIndex) / steps, 0.0, 1.0) : 0.0;
	return setParamNormalized(it->programParamId, norm, 0);
}

} // namespace lmms
