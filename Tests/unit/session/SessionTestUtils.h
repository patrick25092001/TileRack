// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Shared fixture for the session tests: a temp data directory (the user's real config/catalog stay untouched), a test
// config text, a catalog cache listing the fakes, a FakeInstanceFactory, an optional MacroBank and a listener that
// records every session callback.

#include "framework/TestFramework.h"
#include "framework/FakePlugins.h"
#include "framework/FakeInstanceFactory.h"
#include "session/RackSession.h"
#include "cfg/Paths.h"

#include <set>
#include <thread>

namespace tr::test::sessiontest
{

using tr::RackSession;
using tr::Notification;
using tr::wm::WindowId;
using Spec = FakePlugin::Spec;

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

inline void pumpMessages (int milliseconds = 30)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds);
}

/** getDataDirectory() points at a fresh temp folder while this object lives. */
struct TempDataDir
{
    TempDataDir()
        : dir (juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("TileRackSessionTest-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64())))
    {
        dir.createDirectory();
        tr::cfg::setDataDirectoryOverride (dir);
    }

    ~TempDataDir()
    {
        tr::cfg::setDataDirectoryOverride ({});
        dir.deleteRecursively();
    }

    juce::File dir;
};

/** Records every listener callback in order. */
struct Recorder : public RackSession::Listener
{
    void windowAdded (WindowId id) override
    {
        events.add ("added:" + juce::String ((juce::int64) id));
        known.insert (id);
    }

    void windowAboutToClose (WindowId id) override
    {
        events.add ("close:" + juce::String ((juce::int64) id));

        if (session != nullptr && session->getPlugin (id) == nullptr && ! session->isMissing (id))
            ++closedAfterPluginDied;

        // The instance must still be usable here (the UI deletes the hosted editor now).
        if (session != nullptr)
            if (auto* p = session->getPlugin (id))
                lastClosingName = p->getInstance().getName();

        known.erase (id);
    }

    void layoutChanged() override
    {
        events.add ("layout");

        if (session != nullptr)
            for (auto id : session->getWindowManager().getWindowIds())
                if (known.count (id) == 0)
                    ++layoutBeforeAdded;
    }

    void chainChanged() override      { events.add ("chain"); }
    void configChanged() override     { events.add ("config"); }

    void notificationPosted (const Notification& n) override
    {
        notes.push_back (n);
    }

    bool uiCommand (const juce::String& dispatcher, const juce::String& args) override
    {
        uiCalls.add (dispatcher + "|" + args);
        return handleUi;
    }

    int count (const juce::String& event) const
    {
        int n = 0;

        for (auto& e : events)
            if (e == event)
                ++n;

        return n;
    }

    int indexOf (const juce::String& event) const   { return events.indexOf (event); }

    int countNotes (Notification::Kind kind, const juce::String& containing = {}) const
    {
        int n = 0;

        for (auto& note : notes)
            if (note.kind == kind && (containing.isEmpty() || note.text.contains (containing)))
                ++n;

        return n;
    }

    juce::String lastNoteText() const   { return notes.empty() ? juce::String() : notes.back().text; }

    void clear()
    {
        events.clear();
        notes.clear();
        uiCalls.clear();
    }

    RackSession* session = nullptr;
    juce::StringArray events;
    std::set<WindowId> known;
    std::vector<Notification> notes;
    juce::StringArray uiCalls;
    bool handleUi = false;
    int layoutBeforeAdded = 0;
    int closedAfterPluginDied = 0;
    juce::String lastClosingName;
};

/** The fakes most tests use. */
inline std::vector<Spec> defaultSpecs()
{
    return {
        { .name = "Alpha", .manufacturer = "Acme", .numParameters = 4 },
        { .name = "Beta", .manufacturer = "Acme", .numParameters = 2 },
        { .name = "Gamma", .manufacturer = "Other Audio" },
        { .name = "Delta", .manufacturer = "Other Audio" },
    };
}

/** Writes a plugins.xml cache holding these descriptions, so catalog.findPlugin knows the fakes. */
inline void writeCatalogCache (const juce::File& cacheFile, const juce::Array<juce::PluginDescription>& descs)
{
    juce::XmlElement root ("TILERACKCATALOG");
    root.setAttribute ("version", 1);
    root.setAttribute ("lastScan", juce::String::toHexString (juce::Time::currentTimeMillis()));

    auto* known = root.createNewChildElement ("KNOWNPLUGINS");

    for (auto& d : descs)
        known->addChildElement (d.createXml().release());

    root.writeTo (cacheFile);
}

struct RigOptions
{
    std::vector<Spec> specs = defaultSpecs();
    juce::String configText;            // parsed instead of the user's file
    bool instrument = false;
    bool withMacros = false;
    bool setMonitor = true;
};

/** One session with everything it needs. Members are destroyed session first, data directory last. */
struct Rig
{
    explicit Rig (RigOptions o = {})
        : options (std::move (o))
    {
        for (auto& s : options.specs)
            descs.add (factory.add (s));

        writeCatalogCache (dir.dir.getChildFile ("plugins.xml"), descs);
        config->setTextForTesting (options.configText);

        if (options.withMacros)
            bank = std::make_unique<tr::engine::MacroBank> (*owner);

        session = std::make_unique<RackSession> (options.instrument, &factory);

        if (bank != nullptr)
            session->setMacroBank (bank.get());

        if (options.setMonitor)
            session->getWindowManager().setMonitor ({ 0, 0, 1600, 900 }, juce::BorderSize<int> (32, 0, 0, 0));

        rec.session = session.get();
        session->addListener (&rec);
    }

    ~Rig()
    {
        if (session != nullptr)
            session->removeListener (&rec);

        session.reset();
        bank.reset();
    }

    tr::wm::WindowManager& wm()        { return session->getWindowManager(); }
    tr::engine::RackEngine& engine()   { return session->getEngine(); }

    juce::PluginDescription desc (const juce::String& name) const   { return factory.describe (name); }

    /** Loads a registered fake; returns its window id (kNoWindow on failure). */
    WindowId load (const juce::String& name, RackSession::LoadOptions lo = {})
    {
        WindowId id = tr::wm::kNoWindow;
        session->loadPlugin (factory.describe (name), lo, &id);
        return id;
    }

    FakePlugin* fake (WindowId id) const
    {
        if (auto* p = session->getPlugin (id))
            return dynamic_cast<FakePlugin*> (&p->getInstance());

        return nullptr;
    }

    juce::MemoryBlock state()
    {
        juce::MemoryBlock mb;
        session->getState (mb);
        return mb;
    }

    void setState (const juce::MemoryBlock& mb)   { session->setState (mb.getData(), (int) mb.getSize()); }

    RigOptions options;
    TempDataDir dir;
    juce::SharedResourcePointer<tr::cfg::ConfigManager> config;
    FakeInstanceFactory factory;
    juce::Array<juce::PluginDescription> descs;
    std::unique_ptr<FakePlugin> owner = makeFake ({ .name = "TileRack Owner" });
    std::unique_ptr<tr::engine::MacroBank> bank;
    Recorder rec;
    std::unique_ptr<RackSession> session;
};

inline std::unique_ptr<juce::XmlElement> stateXml (const juce::MemoryBlock& mb)
{
    return juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
}

/** The binary format of AudioProcessor::copyXmlToBinary, but with multi-line text: JUCE 8's single-line writer
    dereferences a null newline string for elements that follow a text node (mixed content), which fuzzed documents
    contain. */
inline juce::MemoryBlock xmlToState (const juce::XmlElement& xml)
{
    juce::MemoryBlock mb;
    juce::MemoryOutputStream out (mb, false);
    const auto text = xml.toString();
    out.writeInt (0x21324356);
    out.writeInt ((int) text.getNumBytesAsUTF8());
    out << text;
    out.writeByte (0);
    out.flush();
    return mb;
}

inline const juce::XmlElement* findPluginElement (const juce::XmlElement& root, WindowId id)
{
    if (auto* plugins = root.getChildByName ("PLUGINS"))
        for (auto* e : plugins->getChildWithTagNameIterator ("PLUGIN"))
            if (e->getStringAttribute ("window").getLargeIntValue() == (juce::int64) id)
                return e;

    return nullptr;
}

/** Runs constant 'level' through session.process for numBlocks blocks; returns the last block. */
inline juce::AudioBuffer<float> runDc (RackSession& session, float level, int numBlocks,
                                       juce::AudioPlayHead* playHead = nullptr)
{
    juce::AudioBuffer<float> io (2, kBlock);
    juce::MidiBuffer midi;

    for (int b = 0; b < numBlocks; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill (io.getWritePointer (ch), level, kBlock);

        midi.clear();
        session.process (io, nullptr, midi, playHead, false);
    }

    return io;
}

} // namespace tr::test::sessiontest
