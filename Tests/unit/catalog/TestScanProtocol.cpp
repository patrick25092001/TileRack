// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CatalogTestUtils.h"

using namespace tr::test::catalog;
namespace scanproto = tr::catalog::scanproto;

TEST_CASE ("catalog/protocol/command line")
{
    const juce::File exe ("C:\\Tools\\TileRackScanner.exe");
    const juce::File plugin ("C:\\Program Files\\Common Files\\VST3\\My Plugin.vst3");
    const juce::File out ("C:\\Temp\\result 1.xml");

    const auto args = scanproto::buildCommandLine (exe, plugin, out);

    REQUIRE (args.size() == 5);
    CHECK_EQ (args[0], exe.getFullPathName());
    CHECK_EQ (args[1], juce::String ("--scan"));
    CHECK_EQ (args[2], plugin.getFullPathName());
    CHECK_EQ (args[3], juce::String ("--out"));
    CHECK_EQ (args[4], out.getFullPathName());
}

TEST_CASE ("catalog/protocol/write and read round trip")
{
    TempFolder temp;
    const auto out = temp.dir.getChildFile ("result.xml");

    juce::OwnedArray<juce::PluginDescription> written;
    written.add (new juce::PluginDescription (makeDescription ("Pro-Q 4", "FabFilter", "C:\\x\\FabFilter Pro-Q 4.vst3", 0x1234)));
    written.add (new juce::PluginDescription (makeDescription ("Serum 2", "Xfer Records", "C:\\x\\Serum2.vst3", 0x5678, true)));

    REQUIRE (scanproto::writeResults (out, juce::File ("C:\\x\\FabFilter Pro-Q 4.vst3"), written, {}));
    REQUIRE (out.existsAsFile());

    juce::OwnedArray<juce::PluginDescription> read;
    juce::String error;
    REQUIRE (scanproto::readResults (out, read, error));
    CHECK (error.isEmpty());
    REQUIRE (read.size() == 2);

    for (int i = 0; i < 2; ++i)
    {
        CHECK_EQ (read[i]->name, written[i]->name);
        CHECK_EQ (read[i]->manufacturerName, written[i]->manufacturerName);
        CHECK_EQ (read[i]->fileOrIdentifier, written[i]->fileOrIdentifier);
        CHECK_EQ (read[i]->uniqueId, written[i]->uniqueId);
        CHECK_EQ (read[i]->isInstrument, written[i]->isInstrument);
        CHECK_EQ (read[i]->createIdentifierString(), written[i]->createIdentifierString());
    }

    const auto xml = juce::parseXML (out);
    REQUIRE (xml != nullptr);
    CHECK (xml->hasTagName ("TILERACKSCAN"));
    CHECK_EQ (xml->getIntAttribute ("version"), 1);
    CHECK_EQ (xml->getStringAttribute ("file"), juce::String ("C:\\x\\FabFilter Pro-Q 4.vst3"));
    CHECK_EQ (temp.dir.getNumberOfChildFiles (juce::File::findFiles), 1);   // no temp file left behind
}

TEST_CASE ("catalog/protocol/read errors")
{
    TempFolder temp;
    juce::OwnedArray<juce::PluginDescription> results;
    juce::String error;

    // Missing file (the scanner crashed before writing).
    CHECK (! scanproto::readResults (temp.dir.getChildFile ("nope.xml"), results, error));
    CHECK (error.isNotEmpty());

    // Truncated / garbage file.
    const auto garbage = temp.dir.getChildFile ("garbage.xml");
    garbage.replaceWithText ("<TILERACKSCAN version=\"1\" file=\"x\"><PLUGIN name=\"A\"");
    error.clear();
    CHECK (! scanproto::readResults (garbage, results, error));
    CHECK (error.isNotEmpty());

    // Wrong root element.
    const auto wrongRoot = temp.dir.getChildFile ("wrong.xml");
    wrongRoot.replaceWithText ("<SOMETHINGELSE version=\"1\"/>");
    error.clear();
    CHECK (! scanproto::readResults (wrongRoot, results, error));
    CHECK (error.isNotEmpty());

    // Missing version.
    const auto noVersion = temp.dir.getChildFile ("noversion.xml");
    noVersion.replaceWithText ("<TILERACKSCAN file=\"x\"/>");
    error.clear();
    CHECK (! scanproto::readResults (noVersion, results, error));

    // The scanner reported an error.
    const auto reported = temp.dir.getChildFile ("reported.xml");
    REQUIRE (scanproto::writeResults (reported, juce::File ("C:\\x\\Broken.vst3"), {}, "it exploded"));
    error.clear();
    CHECK (! scanproto::readResults (reported, results, error));
    CHECK_EQ (error, juce::String ("it exploded"));

    // A valid file without plugins is a failure too.
    const auto empty = temp.dir.getChildFile ("empty.xml");
    REQUIRE (scanproto::writeResults (empty, juce::File ("C:\\x\\Empty.vst3"), {}, {}));
    error.clear();
    CHECK (! scanproto::readResults (empty, results, error));
    CHECK (error.isNotEmpty());

    CHECK_EQ (results.size(), 0);
}

TEST_CASE ("catalog/protocol/runScanner argument errors")
{
    TempFolder temp;
    const auto out = temp.dir.getChildFile ("out.xml");

    CHECK_EQ (scanproto::runScanner ({}), 2);
    CHECK_EQ (scanproto::runScanner ({ "--scan" }), 2);
    CHECK_EQ (scanproto::runScanner ({ "--scan", "C:\\x\\a.vst3" }), 2);                       // no --out
    CHECK_EQ (scanproto::runScanner ({ "--scan", "relative.vst3", "--out", out.getFullPathName() }), 2);
    CHECK_EQ (scanproto::runScanner ({ "--out", out.getFullPathName() }), 2);                  // no --scan
    CHECK (! out.exists());
}

TEST_CASE ("catalog/protocol/runScanner reports missing and invalid files")
{
    TempFolder temp;
    const auto out = temp.dir.getChildFile ("out.xml");

    CHECK_EQ (scanproto::runScanner ({ "--scan", temp.dir.getChildFile ("missing.vst3").getFullPathName(),
                                       "--out", out.getFullPathName() }), 3);
    juce::OwnedArray<juce::PluginDescription> results;
    juce::String error;
    CHECK (! scanproto::readResults (out, results, error));
    CHECK (error.containsIgnoreCase ("not found"));

    const auto garbage = temp.dir.getChildFile ("Garbage.vst3");
    garbage.replaceWithText ("this is not a VST3 plugin");
    out.deleteFile();

    CHECK_EQ (scanproto::runScanner ({ "--scan", "\"" + garbage.getFullPathName() + "\"",   // quoted args are accepted
                                       "--out", out.getFullPathName() }), 3);
    error.clear();
    CHECK (! scanproto::readResults (out, results, error));
    CHECK (error.isNotEmpty());
    CHECK_EQ (results.size(), 0);
}

TEST_CASE ("catalog/protocol/scanner exe scans a real plugin")
{
    const auto plugin = findInstalledPlugin ("kHs Gain.vst3");

    if (plugin == juce::File())
        SKIP_TEST ("kHs Gain.vst3 is not installed");

    const auto exe = builtScannerExecutable();
    REQUIRE_MSG (exe.existsAsFile(), exe.getFullPathName());

    TempFolder temp;
    const auto out = temp.dir.getChildFile ("result.xml");

    juce::ChildProcess process;
    REQUIRE (process.start (scanproto::buildCommandLine (exe, plugin, out), 0));
    REQUIRE (process.waitForProcessToFinish (60000));
    CHECK_EQ ((int) process.getExitCode(), 0);

    juce::OwnedArray<juce::PluginDescription> results;
    juce::String error;
    REQUIRE_MSG (scanproto::readResults (out, results, error), error);
    REQUIRE (results.size() >= 1);
    CHECK_EQ (results[0]->name, juce::String ("kHs Gain"));
    CHECK (results[0]->manufacturerName.containsIgnoreCase ("kilohearts"));
    CHECK_EQ (results[0]->pluginFormatName, juce::String ("VST3"));
}

TEST_CASE ("catalog/protocol/scanner exe handles a garbage file")
{
    const auto exe = builtScannerExecutable();
    REQUIRE_MSG (exe.existsAsFile(), exe.getFullPathName());

    TempFolder temp;
    const auto garbage = temp.dir.getChildFile ("Not A Plugin.vst3");
    garbage.replaceWithText ("garbage");
    const auto out = temp.dir.getChildFile ("result.xml");

    juce::ChildProcess process;
    REQUIRE (process.start (scanproto::buildCommandLine (exe, garbage, out), 0));
    REQUIRE (process.waitForProcessToFinish (60000));
    CHECK_EQ ((int) process.getExitCode(), 3);

    juce::OwnedArray<juce::PluginDescription> results;
    juce::String error;
    CHECK (! scanproto::readResults (out, results, error));
    CHECK (error.isNotEmpty());
}
