// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"
#include "cfg/ConfigManager.h"

using namespace tr;
using namespace tr::cfg;
using tr::test::describeMessages;
using tr::test::ScopedDataDirectory;

namespace
{
    struct CountingListener : ConfigManager::Listener
    {
        void configReloaded (const Config& c) override
        {
            ++calls;
            lastGapsIn = c.gapsIn;
        }

        int calls = 0;
        int lastGapsIn = -1;
    };

    /** Rewrites a file and moves its modification time forward, so a 1 s polling granularity always sees it. */
    void editExternally (const juce::File& f, const juce::String& text, int secondsAhead = 5)
    {
        f.replaceWithText (text);
        f.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (secondsAhead));
    }

    /** Runs the message loop until 'condition' holds or the timeout passes. */
    template <typename Condition>
    bool runUntil (Condition condition, int timeoutMs = 4000)
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;

        while (! condition() && juce::Time::getMillisecondCounter() < end)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

        return condition();
    }
}

TEST_CASE ("cfg/manager/writes the default file when missing")
{
    ScopedDataDirectory data;
    REQUIRE (! data.file ("tilerack.conf").exists());

    ConfigManager manager;

    CHECK (manager.getFile() == data.file ("tilerack.conf"));
    REQUIRE (data.file ("tilerack.conf").existsAsFile());
    CHECK (data.file ("tilerack.conf").loadFileAsString().contains ("$mainMod = ALT"));
    CHECK_MSG (manager.get().messages.empty(), describeMessages (manager.get()));
    CHECK (manager.get().binds.size() > 40);
    CHECK (manager.getText().contains ("bind = $mainMod, Q, killactive"));
}

TEST_CASE ("cfg/manager/keeps an existing file")
{
    ScopedDataDirectory data;
    data.file ("tilerack.conf").replaceWithText ("general:gaps_in = 42\n");

    ConfigManager manager;
    CHECK_EQ (manager.get().gapsIn, 42);
    CHECK (manager.get().binds.empty());
    CHECK (manager.getText().contains ("gaps_in = 42"));
    CHECK_EQ (data.file ("tilerack.conf").loadFileAsString().trim(), juce::String ("general:gaps_in = 42"));
}

TEST_CASE ("cfg/manager/reload() after an external edit notifies listeners")
{
    ScopedDataDirectory data;
    data.file ("tilerack.conf").replaceWithText ("general:gaps_in = 1\n");

    ConfigManager manager;
    CountingListener listener;
    manager.addListener (&listener);

    editExternally (data.file ("tilerack.conf"), "general:gaps_in = 2\n");
    manager.reload();

    CHECK_EQ (manager.get().gapsIn, 2);
    CHECK_EQ (listener.calls, 1);
    CHECK_EQ (listener.lastGapsIn, 2);

    manager.reload();   // notifies even if unchanged
    CHECK_EQ (listener.calls, 2);

    manager.removeListener (&listener);
    manager.reload();
    CHECK_EQ (listener.calls, 2);
}

TEST_CASE ("cfg/manager/hot reload from the polling timer")
{
    ScopedDataDirectory data;
    data.file ("tilerack.conf").replaceWithText ("general:gaps_in = 1\n");

    ConfigManager manager;
    CountingListener listener;
    manager.addListener (&listener);

    // nothing changed: the timer must not reload
    juce::MessageManager::getInstance()->runDispatchLoopUntil (1300);
    CHECK_EQ (listener.calls, 0);

    editExternally (data.file ("tilerack.conf"), "general:gaps_in = 3\nbind = ALT, Q, killactive\n");
    CHECK (runUntil ([&] { return listener.calls > 0; }));
    CHECK_EQ (manager.get().gapsIn, 3);
    CHECK_EQ ((int) manager.get().binds.size(), 1);

    // exactly one reload per change
    juce::MessageManager::getInstance()->runDispatchLoopUntil (1300);
    CHECK_EQ (listener.calls, 1);

    manager.removeListener (&listener);
}

TEST_CASE ("cfg/manager/hot reload when a sourced file changes")
{
    ScopedDataDirectory data;
    data.file ("extra.conf").replaceWithText ("general:gaps_out = 4\n");
    data.file ("tilerack.conf").replaceWithText ("source = extra.conf\n");

    ConfigManager manager;
    CHECK_EQ (manager.get().gapsOut, 4);

    CountingListener listener;
    manager.addListener (&listener);

    editExternally (data.file ("extra.conf"), "general:gaps_out = 8\n");
    CHECK (runUntil ([&] { return listener.calls > 0; }));
    CHECK_EQ (manager.get().gapsOut, 8);

    manager.removeListener (&listener);
}

TEST_CASE ("cfg/manager/save writes the file, reloads and notifies")
{
    ScopedDataDirectory data;
    ConfigManager manager;
    CountingListener listener;
    manager.addListener (&listener);

    CHECK (manager.save ("general:gaps_in = 17\n# saved from the config panel\n"));
    CHECK_EQ (manager.get().gapsIn, 17);
    CHECK_EQ (listener.calls, 1);
    CHECK_EQ (listener.lastGapsIn, 17);
    CHECK (data.file ("tilerack.conf").loadFileAsString().contains ("gaps_in = 17"));
    CHECK (manager.getText().contains ("saved from the config panel"));

    // the save itself must not trigger a second reload from the timer
    juce::MessageManager::getInstance()->runDispatchLoopUntil (1300);
    CHECK_EQ (listener.calls, 1);

    // errors are reported, not fatal
    CHECK (manager.save ("general:gaps_in = nope\n"));
    CHECK (manager.get().hasErrors());
    CHECK_EQ (manager.get().gapsIn, 5);

    manager.removeListener (&listener);
}

TEST_CASE ("cfg/manager/setTextForTesting never touches the file")
{
    ScopedDataDirectory data;
    data.file ("tilerack.conf").replaceWithText ("general:gaps_in = 1\n");

    ConfigManager manager;
    CountingListener listener;
    manager.addListener (&listener);

    manager.setTextForTesting ("general:gaps_in = 9\n");
    CHECK_EQ (manager.get().gapsIn, 9);
    CHECK_EQ (manager.getText(), juce::String ("general:gaps_in = 9\n"));

    editExternally (data.file ("tilerack.conf"), "general:gaps_in = 2\n");
    juce::MessageManager::getInstance()->runDispatchLoopUntil (1300);
    CHECK_EQ (manager.get().gapsIn, 9);

    manager.reload();   // re-applies the test text
    CHECK_EQ (manager.get().gapsIn, 9);
    CHECK_EQ (listener.calls, 1);

    CHECK (manager.save ("general:gaps_in = 11\n"));
    CHECK_EQ (manager.get().gapsIn, 11);
    CHECK_EQ (data.file ("tilerack.conf").loadFileAsString().trim(), juce::String ("general:gaps_in = 2"));

    manager.removeListener (&listener);
}

TEST_CASE ("cfg/manager/shared through SharedResourcePointer")
{
    ScopedDataDirectory data;

    juce::SharedResourcePointer<ConfigManager> a;
    juce::SharedResourcePointer<ConfigManager> b;

    CHECK (&a->get() == &b->get());
    a->setTextForTesting ("general:gaps_out = 3");
    CHECK_EQ (b->get().gapsOut, 3);
}

TEST_CASE ("cfg/manager/recreates a deleted file on reload")
{
    ScopedDataDirectory data;
    ConfigManager manager;

    data.file ("tilerack.conf").deleteFile();
    manager.reload();

    CHECK (data.file ("tilerack.conf").existsAsFile());
    CHECK (! manager.get().hasErrors());
    CHECK (! manager.get().binds.empty());
}

// Review finding state-8: the stamps are taken before the file is read, so a save that lands in between reloads.
TEST_CASE ("cfg/manager/a save that lands while the file is being read is reloaded on the next poll")
{
    ScopedDataDirectory data;
    const auto conf = data.file ("tilerack.conf");
    conf.replaceWithText ("general:gaps_in = 1\n");

    ConfigManager manager;
    CountingListener listener;
    manager.addListener (&listener);

    bool fired = false;
    manager.setAfterReadHookForTesting ([&]
    {
        if (! fired)
        {
            fired = true;
            editExternally (conf, "general:gaps_in = 6\n");   // the editor's write finishes right after our read
        }
    });

    manager.reload();
    CHECK (fired);
    CHECK_EQ (manager.get().gapsIn, 1);          // read before the write

    manager.pollForTesting();
    CHECK_EQ (manager.get().gapsIn, 6);          // the write is not lost
    CHECK_EQ (listener.calls, 2);

    manager.pollForTesting();                    // and nothing more to do
    CHECK_EQ (listener.calls, 2);

    manager.setAfterReadHookForTesting ({});
    manager.removeListener (&listener);
}

TEST_CASE ("cfg/manager/a config file missing for one poll is not replaced by the defaults")
{
    ScopedDataDirectory data;
    const auto conf = data.file ("tilerack.conf");
    conf.replaceWithText ("general:gaps_in = 13\n");

    ConfigManager manager;
    CountingListener listener;
    manager.addListener (&listener);

    // An editor's delete-and-rename save: missing for one poll, then back with the new text.
    conf.deleteFile();
    manager.pollForTesting();
    CHECK (! conf.exists());
    CHECK_EQ (manager.get().gapsIn, 13);
    CHECK_EQ (listener.calls, 0);

    editExternally (conf, "general:gaps_in = 14\n");
    manager.pollForTesting();
    CHECK_EQ (manager.get().gapsIn, 14);
    CHECK_EQ (conf.loadFileAsString().trim(), juce::String ("general:gaps_in = 14"));
    CHECK_EQ (listener.calls, 1);

    // Really deleted (missing on two polls in a row): a fresh default file, like at startup.
    conf.deleteFile();
    manager.pollForTesting();
    CHECK (! conf.exists());
    manager.pollForTesting();
    CHECK (conf.existsAsFile());
    CHECK (conf.loadFileAsString().contains ("$mainMod = ALT"));
    CHECK_EQ (manager.get().gapsIn, 5);
    CHECK_EQ (listener.calls, 2);

    manager.removeListener (&listener);
}

// Review finding state-7: a sourced file that doesn't exist yet and new matches of a sourced glob are watched too.
TEST_CASE ("cfg/manager/hot reload when a missing sourced file is created or a sourced glob gets a new match")
{
    ScopedDataDirectory data;
    const auto confD = data.file ("conf.d");
    confD.createDirectory();
    confD.getChildFile ("a.conf").replaceWithText ("general:gaps_in = 2\n");
    data.file ("tilerack.conf").replaceWithText ("source = later.conf\nsource = conf.d/*.conf\n");

    ConfigManager manager;
    CHECK (manager.get().hasErrors());           // later.conf: file not found
    CHECK_EQ (manager.get().gapsIn, 2);
    CHECK (manager.get().watchedSources.contains (data.file ("later.conf").getFullPathName()));

    CountingListener listener;
    manager.addListener (&listener);

    manager.pollForTesting();
    CHECK_EQ (listener.calls, 0);

    data.file ("later.conf").replaceWithText ("general:gaps_out = 9\n");
    manager.pollForTesting();
    CHECK_EQ (listener.calls, 1);
    CHECK_EQ (manager.get().gapsOut, 9);
    CHECK_MSG (! manager.get().hasErrors(), describeMessages (manager.get()));

    confD.getChildFile ("b.conf").replaceWithText ("general:border_size = 4\n");
    manager.pollForTesting();
    CHECK_EQ (listener.calls, 2);
    CHECK_EQ (manager.get().borderSize, 4);
    CHECK_EQ (manager.get().gapsIn, 2);

    // a file that doesn't match the pattern changes nothing
    confD.getChildFile ("notes.txt").replaceWithText ("hello");
    manager.pollForTesting();
    CHECK_EQ (listener.calls, 2);

    manager.removeListener (&listener);
}
