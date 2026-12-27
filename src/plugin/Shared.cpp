// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "Shared.h"
#include "gui/AmbienceGui.hpp"

using namespace juce;

namespace visor
{
namespace
{
PropertiesFile::Options settingsOptions()
{
    PropertiesFile::Options o;
    o.applicationName = "VaporVisor";
    o.filenameSuffix = ".settings";
    o.folderName = "VaporVisor";
    o.osxLibrarySubFolder = "Application Support";
    o.commonToAllUsers = false;
    o.storageFormat = PropertiesFile::storeAsXML;
    return o;
}
}

Shared::Shared()
{
    settings = std::make_unique<PropertiesFile> (settingsOptions());
    lightTheme = settings->getBoolValue ("lightTheme", false);
    colour = jlimit (0, ambience::AmbienceGui::kNumAccents, settings->getIntValue ("colour", 0));
    wetByDefault = settings->getBoolValue ("wetByDefault", false);
    setsFolded = settings->getBoolValue ("setsFolded", false);
    sets.rescan();
    packBuilder.onDone = [this] { sets.rescan(); };
}

void Shared::store (const char* key, const var& value)
{
    settings->setValue (key, value);
    settings->saveIfNeeded();
}

// ---- IR pack

File Shared::packTarget (const VaporBank& bank)
{
    return SetFiles::userFolder().getChildFile (File::createLegalFileName (bank.setName()) + ".irpack");
}

String Shared::buildPack (const std::shared_ptr<VaporBank>& bank)
{
    if (bank == nullptr || ! bank->canGenerate()) return "An IR pack is built from a data file.";
    if (packBuilder.isBusy()) return "Another IR pack is being built.";
    packBuilder.start (bank, packTarget (*bank));
    return {};
}

bool Shared::canCarryOnPack (const VaporBank& bank) const
{
    return bank.canGenerate() && ! packBuilder.isBusy() && PackWriter::canCarryOn (packTarget (bank), bank.packHeader (bank.size()));
}

// ---- where new instances start

String Shared::getFirstSetId() const
{
    String start, last;
    {
        std::lock_guard<std::mutex> lk (lock);
        start = Library::setOf (settings->getValue ("startProgram"));
        last = settings->getValue ("lastSet");
    }
    SetEntry entry;
    for (const auto& id : { start, last })
        if (id.isNotEmpty() && sets.find (id, entry)) return id;
    const auto all = sets.list();
    return all.empty() ? String() : all.front().id;
}

void Shared::setLastSetId (const String& id)
{
    std::lock_guard<std::mutex> lk (lock);
    store ("lastSet", id);
}

const Program* Shared::startProgram (const Library& library) const
{
    if (const auto* chosen = library.find (getStartProgramId())) return chosen;
    return library.defaultProgram();
}

String Shared::getStartProgramId() const
{
    std::lock_guard<std::mutex> lk (lock);
    return settings->getValue ("startProgram");
}

void Shared::setStartProgramId (const String& id)
{
    std::lock_guard<std::mutex> lk (lock);
    if (id.isEmpty()) settings->removeValue ("startProgram");
    else settings->setValue ("startProgram", id);
    settings->saveIfNeeded();
}

// ---- options

concert7::GroupMask Shared::getKeptGroups() const
{
    std::lock_guard<std::mutex> lk (lock);
    return (concert7::GroupMask) settings->getIntValue ("keptGroups", (int) concert7::groupBit (concert7::ParamGroup::Output));
}

void Shared::setKeptGroups (concert7::GroupMask mask)
{
    std::lock_guard<std::mutex> lk (lock);
    store ("keptGroups", (int) mask);
}

void Shared::setLightTheme (bool on)
{
    std::lock_guard<std::mutex> lk (lock);
    lightTheme = on;
    store ("lightTheme", on);
}

void Shared::setColour (int c)
{
    std::lock_guard<std::mutex> lk (lock);
    colour = c;
    store ("colour", c);
}

void Shared::setWetByDefault (bool on)
{
    std::lock_guard<std::mutex> lk (lock);
    wetByDefault = on;
    store ("wetByDefault", on);
}

void Shared::setSetsFolded (bool on)
{
    std::lock_guard<std::mutex> lk (lock);
    setsFolded = on;
    store ("setsFolded", on);
}
}
