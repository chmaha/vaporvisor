// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#include "Editor.h"
#include "gui/Banks.hpp"
#include <cmath>

namespace visor
{
using namespace juce;
using namespace concert7;

namespace
{
const char* idOf (int k)
{
    switch (k)
    {
        case 0: return ParamID::mix;           case 2: return ParamID::decay;       case 3: return ParamID::lowFreq;
        case 4: return ParamID::lowMult;       case 5: return ParamID::highFreq;    case 6: return ParamID::highMult;
        case 10: return ParamID::predelay;     case 23: return ParamID::erPattern;  case 24: return ParamID::erRolloff;
        case 25: return ParamID::lateRolloff;  case 26: return ParamID::delayTime;  case 27: return ParamID::delayLevel;
        case 28: return ParamID::delaySync;    case 29: return ParamID::delayNote;
        case 31: return SkyID::duckOn;         case 32: return SkyID::duckTrim;      case 33: return SkyID::duckAttack;
        case 34: return ParamID::duckSidechain; case 35: return ParamID::predelaySync; case 36: return ParamID::predelayNote;
        case 39: return ParamID::gain;        case 40: return ParamID::early;
        case 41: return ParamID::late;         case 42: return SkyID::vlfLevel;
        case 44: return SkyID::duckRatio;      case 45: return ParamID::duckThreshold; case 46: return ParamID::duckRelease;
        case 47: return SkyID::eqOn;           case 48: return SkyID::eqLoCutOn;     case 49: return SkyID::eqLoCutFreq;
        case 50: return SkyID::eqLowOn;        case 51: return SkyID::eqLowShelf;    case 52: return SkyID::eqLowFreq;
        case 53: return SkyID::eqLowGain;      case 54: return SkyID::eqLowQ;        case 55: return SkyID::eqMidOn;
        case 56: return SkyID::eqMidFreq;      case 57: return SkyID::eqMidGain;     case 58: return SkyID::eqMidQ;
        case 59: return SkyID::eqHighOn;       case 60: return SkyID::eqHighShelf;   case 61: return SkyID::eqHighFreq;
        case 62: return SkyID::eqHighGain;     case 63: return SkyID::eqHighQ;       case 64: return SkyID::eqHiCutOn;
        case 65: return SkyID::eqHiCutFreq;    case 81: return SkyID::duckMode;
        case 78: return SkyID::motionSpin;     case 79: return SkyID::motionWander;  case 80: return SkyID::motionDepth;
        case ambience::GuiSurround::kMode: return SurID::mode;
        case ambience::GuiSurround::kXfeed: return SurID::xfeed;
        case ambience::GuiSurround::kXdelay: return SurID::xdelay;
        case ambience::GuiSurround::kToCentre: return SurID::toCentre;
        case ambience::GuiSurround::kHardCentre: return SurID::hardCentre;
        case ambience::GuiSurround::kFlip: return SurID::flip;
        default:
            if (k >= ambience::GuiSurround::kTrim0 && k < ambience::GuiSurround::kTrim0 + 6) return SurID::trim[k - ambience::GuiSurround::kTrim0];
            if (k >= ambience::GuiSurround::kDelay0 && k < ambience::GuiSurround::kDelay0 + 6) return SurID::delay[k - ambience::GuiSurround::kDelay0];
            if (k >= ambience::GuiSurround::kWidth0 && k < ambience::GuiSurround::kWidth0 + 6) return SurID::width[k - ambience::GuiSurround::kWidth0];
            return nullptr;
    }
}

constexpr int kEarlyLate = ambience::GuiParams::kEarlyLate;
constexpr int kEarly = 40, kLate = 41;
constexpr double kBalanceRangeDb = 20.0;
constexpr double kBalanceOffAt = 0.999;

float meterPos (double peak)
{
    static const double bp[9] = { -60, -48, -24, -12, -6, -3, 0, 3, 6 };
    const double db = 20.0 * std::log10 (std::max (peak, 1e-9));
    if (db <= bp[0]) return 0.0f;
    if (db >= bp[8]) return 1.0f;
    for (int i = 0; i < 8; ++i)
        if (db <= bp[i + 1]) return (float) ((i + (db - bp[i]) / (bp[i + 1] - bp[i])) / 8.0);
    return 1.0f;
}

}

VisorEditor::VisorEditor (VisorProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    for (int k = 0; k < ambience::GuiParams::kCount; ++k)
        if (const char* id = idOf (k))
            params[(size_t) k] = proc.getAPVTS().getParameter (id);
    buildBank();
    gui = std::make_unique<ambience::HexGui> (bank, *this);
    gui->setFolded (proc.getShared().areSetsFolded());
    gui->setProgram (std::min (bank.numPrograms - 1, proc.getProgramIndex()));
    gui->setLock (proc.getShared().isKept (ParamGroup::Output));
    lastLock = gui->locked();
    if (sets.empty()) gui->openSetup();
    lastDesignW = gui->designWidth();
    importsSeen = proc.getShared().getImporter().getResult().serial;
    ambience::loadGuiFonts (gfx);
    setResizable (true, false);
    applyConstraints();
    setSize (gui->designWidth(), gui->designHeight());
    setWantsKeyboardFocus (false);
    proc.setMetersShown (true);
    startTimerHz (30);
}

VisorEditor::~VisorEditor()
{
    stopTimer();
    proc.setMetersShown (false);
    PopupMenu::dismissAllActiveMenus();
}

void VisorEditor::buildBank()
{
    proc.getShared().getSets().openAll();
    names.clear();
    cats.clear();
    catPtrs.clear();
    programs.clear();
    darkAccents.assign (1, 0);
    lightAccents.assign (1, 0);
    shown = proc.library();
    setsSeen = proc.getShared().getSets().revision();
    sets.clear();
    setIds.clear();
    const auto currentSet = shownSetId = proc.getSetId();
    for (const auto& e : proc.getShared().getSets().list())
    {
        String detail = String (e.programs) + (e.programs == 1 ? " program" : " programs");
        if (e.data == File()) detail << ", IR pack";
        else if (e.pack != File()) detail << ", with IR pack";
        if (! e.own()) detail << ", " << e.place;
        sets.push_back ({ e.name.toStdString(), detail.toStdString(), e.id == currentSet && ! shown->empty(), e.own() });
        setIds.add (e.id);
    }
    cats.push_back ("All");
    for (const auto& s : shown->getSections())
    {
        cats.push_back (s.name.toStdString());
        darkAccents.push_back (s.dark);
        lightAccents.push_back (s.light);
    }
    const auto& progs = shown->getPrograms();
    names.reserve (progs.size() + 1);
    for (const auto& pr : progs) names.push_back ((String (pr.number).paddedLeft ('0', 2) + " " + pr.name).toStdString());
    if (names.empty())
    {
        cats.push_back ("Start");
        names.push_back (sets.empty() ? "Get a set" : "Choose a set");
    }
    for (const auto& c : cats) catPtrs.push_back (c.c_str());
    programs.resize (names.size());
    for (size_t i = 0; i < names.size(); ++i)
    {
        programs[i].name = names[i].c_str();
        programs[i].cat = i < progs.size() ? 1 + progs[i].section : 1;
    }
    static const char* const setNames[] = { "VaporVisor" };
    bank.programs = programs.data();
    bank.numPrograms = (int) programs.size();
    bank.cats = catPtrs.data();
    bank.numCats = (int) catPtrs.size();
    bank.title = &ambience::visorTitle();
    bank.ready = ! shown->empty();
    bank.darkAccents = &darkAccents;
    bank.lightAccents = &lightAccents;
    bank.sets = &sets;
    bank.variant = 2;
    bank.numParams = 0;
    bank.numSets = 1;
    bank.setNames = setNames;
    bank.catSet = nullptr;
}

void VisorEditor::applyConstraints()
{
    const double w = gui->designWidth(), h = gui->designHeight();
    setResizeLimits ((int) (w * 0.5), (int) (h * 0.5), (int) (w * 3), (int) (h * 3));
    if (auto* c = getConstrainer()) c->setFixedAspectRatio (w / h);
}

void VisorEditor::paint (Graphics& g)
{
    const double ps = std::max (1.0, (double) g.getInternalContext().getPhysicalPixelScaleFactor());
    if (std::abs (ps - pixScale) > 1e-3) pixScale = ps;
    const int w = std::max (1, (int) std::lround (getWidth() * pixScale)), h = std::max (1, (int) std::lround (getHeight() * pixScale));
    gui->draw (gfx, w, h);
    if (image.getWidth() != w || image.getHeight() != h) image = Image (Image::ARGB, w, h, false);
    {
        Image::BitmapData bd (image, Image::BitmapData::writeOnly);
        const uint32_t* src = gfx.pixels();
        for (int y = 0; y < h; ++y)
        {
            auto* row = reinterpret_cast<uint32_t*> (bd.getLinePointer (y));
            for (int x = 0; x < w; ++x) row[x] = src[(size_t) y * (size_t) w + (size_t) x] | 0xff000000u;
        }
    }
    g.setImageResamplingQuality (Graphics::highResamplingQuality);
    g.drawImage (image, Rectangle<float> (0, 0, (float) getWidth(), (float) getHeight()));
}

void VisorEditor::resized() { repaint(); }

void VisorEditor::feed (const MouseEvent& e, bool left, double wheel)
{
    in.mouseX = e.position.x * pixScale;
    in.mouseY = e.position.y * pixScale;
    in.left = left;
    in.ctrl = e.mods.isCtrlDown() || e.mods.isCommandDown();
    in.wheel = wheel;
    in.now = Time::getMillisecondCounterHiRes() * 0.001;
    dragSource = &const_cast<MouseInputSource&> (e.source);
    if (gui->update (in)) repaint();
    in.wheel = 0;
}

void VisorEditor::mouseDown (const MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        in.right = true;
        feed (e, false, 0);
        in.right = false;
        return;
    }
    if (e.mods.isLeftButtonDown()) feed (e, true, 0);
}
void VisorEditor::mouseUp (const MouseEvent& e) { feed (e, false, 0); }
void VisorEditor::mouseDrag (const MouseEvent& e) { feed (e, e.mods.isLeftButtonDown(), 0); }
void VisorEditor::mouseMove (const MouseEvent& e) { feed (e, false, 0); }
void VisorEditor::mouseExit (const MouseEvent&)
{
    if (in.left) return;
    in.mouseX = -1000;
    in.mouseY = -1000;
    if (gui->update (in)) repaint();
}
void VisorEditor::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    feed (e, e.mods.isLeftButtonDown(), w.deltaY > 0 ? 1.0 : (w.deltaY < 0 ? -1.0 : 0.0));
}

RangedAudioParameter* VisorEditor::at (int k) const
{
    return k >= 0 && k < ambience::GuiParams::kCount ? params[(size_t) k] : nullptr;
}

double VisorEditor::balance() const
{
    const double early = at (kEarly)->convertFrom0to1 (at (kEarly)->getValue());
    const double late = at (kLate)->convertFrom0to1 (at (kLate)->getValue());
    return jlimit (-1.0, 1.0, (std::min (0.0, late) - std::min (0.0, early)) / kBalanceRangeDb);
}

float VisorEditor::param (int k) const
{
    if (k >= ambience::GuiMeters::kBase) return k - ambience::GuiMeters::kBase < ambience::GuiMeters::kNum ? meters[(size_t) (k - ambience::GuiMeters::kBase)] : 0.0f;
    if (k == kEarlyLate) return (float) (0.5 * (1.0 + balance()));
    if (auto* p = at (k)) return p->getValue();
    return 0.0f;
}

void VisorEditor::beginEdit (int k)
{
    if (k == kEarlyLate) { at (kEarly)->beginChangeGesture(); at (kLate)->beginChangeGesture(); return; }
    if (auto* p = at (k)) p->beginChangeGesture();
    switchOnEqFor (k);
}

void VisorEditor::switchOnEqFor (int k)
{
    int band = -1;
    if (k == 49) band = 48;
    else if (k >= 52 && k <= 54) band = 50;
    else if (k >= 56 && k <= 58) band = 55;
    else if (k >= 61 && k <= 63) band = 59;
    else if (k == 65) band = 64;
    if (band < 0) return;
    for (int s : { band, 47 })
        if (auto* p = at (s); p != nullptr && p->getValue() < 0.5f)
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (1.0f);
            p->endChangeGesture();
        }
}

void VisorEditor::setParam (int k, float v)
{
    if (k == kEarlyLate)
    {
        const double b = 2.0 * jlimit (0.0f, 1.0f, v) - 1.0;
        const auto side = [] (double x) { return x >= kBalanceOffAt ? (double) kLevelOffDb : -x * kBalanceRangeDb; };
        const double earlyDb = b > 0 ? side (b) : 0.0, lateDb = b < 0 ? side (-b) : 0.0;
        for (auto [pk, db] : { std::pair { kEarly, earlyDb }, std::pair { kLate, lateDb } })
        {
            auto* p = at (pk);
            const float nv = p->convertTo0to1 ((float) db);
            if (p->getValue() != nv) p->setValueNotifyingHost (nv);
        }
        return;
    }
    if (auto* p = at (k)) p->setValueNotifyingHost (v);
}

void VisorEditor::endEdit (int k)
{
    if (k == kEarlyLate) { at (kEarly)->endChangeGesture(); at (kLate)->endChangeGesture(); return; }
    if (auto* p = at (k)) p->endChangeGesture();
}

std::string VisorEditor::valueText (int k, double v) const
{
    if (k == kEarlyLate)
    {
        const double b = 2.0 * v - 1.0;
        const auto twenty = [] (double x) {
            if (x <= 0.0) return 20;
            if (x >= kBalanceOffAt) return 0;
            return jlimit (1, 20, roundToInt (20.0 - x * kBalanceRangeDb));
        };
        return (String (twenty (b)) + "/" + String (twenty (-b))).toStdString();
    }
    auto* p = at (k);
    if (p == nullptr) return {};
    if (auto* c = dynamic_cast<AudioParameterChoice*> (p))
    {
        const int i = jlimit (0, c->choices.size() - 1, roundToInt (v * (c->choices.size() - 1)));
        return c->choices[i].upToFirstOccurrenceOf (" (", false, false).toStdString();
    }
    return p->getText ((float) v, 0).toStdString();
}

float VisorEditor::defaultValue (int k) const
{
    if (k == kEarlyLate)
    {
        const float early = proc.factoryValue (ParamID::early), late = proc.factoryValue (ParamID::late);
        if (std::isnan (early) || std::isnan (late)) return 0.5f;
        return (float) (0.5 * (1.0 + jlimit (-1.0, 1.0, (std::min (0.0f, late) - std::min (0.0f, early)) / kBalanceRangeDb)));
    }
    auto* p = at (k);
    if (p == nullptr) return 0.0f;
    if (const float f = proc.factoryValue (p->paramID); ! std::isnan (f))
        return p->convertTo0to1 (f);
    return p->getDefaultValue();
}

double VisorEditor::centre (int k) const
{
    if (k == kEarlyLate) return 0.5;
    switch (k)
    {
        case 32: case 39: case 40: case 41: case 42: case 53: case 57: case 62:
        case 82: case 83: case 84: case 85: case 86: case 87:
            if (auto* p = at (k)) return p->convertTo0to1 (0.0f);
            return 0.0;
        case 4: case 6:
            if (auto* p = at (k)) return p->convertTo0to1 (1.0f);
            return 0.0;
        default: return 0.0;
    }
}

std::vector<std::string> VisorEditor::choiceNames (int k) const
{
    std::vector<std::string> out;
    if (auto* c = dynamic_cast<AudioParameterChoice*> (at (k)))
        for (const auto& s : c->choices) out.push_back (s.toStdString());
    return out;
}

std::string VisorEditor::setupMessage() const { return problem.toStdString(); }

void VisorEditor::setupAction (int action, int index)
{
    namespace A = ambience::SetupAction;
    auto& shared = proc.getShared();
    if (action == A::kOpenWebsite) URL ("https://chmaha.github.io/vapor/").launchInDefaultBrowser();
    else if (action == A::kOnlineSet)
    {
        using Phase = SetDownload::Phase;
        auto& download = shared.getDownload();
        if (online == nullptr || ! isPositiveAndBelow (index, (int) online->size())) return;
        const auto& set = (*online)[(size_t) index];
        const auto phase = download.getState (set.id).phase;
        SetEntry have;
        if (phase == Phase::Downloading || phase == Phase::Waiting) download.stop (set.id);
        else if (phase == Phase::Checking) return;
        else if (shared.getSets().find (set.id, have) && have.pack != File()) removeSet (have.id);
        else if (set.playable()) download.start (set);
    }
    else if (action == A::kOpenFolder)
    {
        const auto folder = SetFiles::userFolder();
        if (folder.createDirectory()) folder.revealToUser();
        else showProblem ("Cannot open " + folder.getFullPathName() + ".");
    }
    else if (action == A::kCancelImport) shared.getImporter().cancel();
    else if (action == A::kFoldSets || action == A::kUnfoldSets) shared.setSetsFolded (action == A::kFoldSets);
    else if (action == A::kSelectSet && isPositiveAndBelow (index, setIds.size())) showProblem (proc.selectSet (setIds[index]));
    else if (action == A::kRemoveSet && isPositiveAndBelow (index, setIds.size())) removeSet (setIds[index]);
    else if (action == A::kChooseFile)
    {
        chooser = std::make_unique<FileChooser> ("Add sets", File::getSpecialLocation (File::userHomeDirectory).getChildFile ("Downloads"), "*.irdata;*.irpack");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                              [safe = Component::SafePointer<VisorEditor> (this)] (const FileChooser& fc) {
                                  if (safe != nullptr) safe->addFiles (fc.getResults());
                              });
    }
}

void VisorEditor::removeSet (const String& id)
{
    SetEntry entry;
    if (! proc.getShared().getSets().find (id, entry) || ! entry.own()) return;
    String text = "Remove " + entry.name + " from VaporVisor? Its files go to the trash:";
    if (entry.ownData) text << "\n" << entry.data.getFullPathName();
    if (entry.ownPack) text << "\n" << entry.pack.getFullPathName();
    AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, kPluginName, text, "Remove", "Keep", this,
                                  ModalCallbackFunction::create ([safe = Component::SafePointer<VisorEditor> (this), id] (int answer) {
                                      if (safe != nullptr && answer == 1) safe->showProblem (safe->proc.getShared().getSets().remove (id));
                                  }));
}

ambience::ImportState VisorEditor::importState() const
{
    const auto s = proc.getShared().getImporter().getState();
    return { s.busy, s.checking, s.progress, s.file.toStdString() };
}

std::string VisorEditor::notice() const { return proc.getStatus().message.replace ("Loading...", "").toStdString(); }

void VisorEditor::fileDragEnter (const StringArray&, int, int) { dragOver = true; }
void VisorEditor::fileDragExit (const StringArray&) { dragOver = false; }

void VisorEditor::presetAction (bool save)
{
    const auto folder = VisorProcessor::presetFolder();
    const String ext = VisorProcessor::kPresetExtension;
    const auto name = File::createLegalFileName (proc.getStatus().presetName) + ext;
    chooser = std::make_unique<FileChooser> (save ? "Save preset" : "Load preset", save ? folder.getChildFile (name) : folder, "*" + ext);
    if (save) folder.createDirectory();
    const int flags = FileBrowserComponent::canSelectFiles
                      | (save ? FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting : FileBrowserComponent::openMode);
    chooser->launchAsync (flags, [safe = Component::SafePointer<VisorEditor> (this), save, ext] (const FileChooser& fc) {
        auto file = fc.getResult();
        if (safe == nullptr || file == File()) return;
        if (save && ! file.hasFileExtension (ext)) file = File (file.getFullPathName() + ext).getNonexistentSibling();
        const auto message = save ? safe->proc.savePreset (file) : safe->proc.loadPreset (file);
        if (message.isNotEmpty())
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, kPluginName, message, "OK", safe.getComponent());
    });
}

std::vector<ambience::OnlineRow> VisorEditor::onlineSets() const
{
    using Phase = SetDownload::Phase;
    auto& shared = proc.getShared();
    std::vector<ambience::OnlineRow> rows;
    if (online == nullptr) return rows;
    for (const auto& set : *online)
    {
        const auto s = shared.getDownload().getState (set.id);
        SetEntry have;
        const bool found = shared.getSets().find (set.id, have);
        ambience::OnlineRow r;
        r.name = set.name.toStdString();
        r.detail = set.about.toStdString();
        const auto size = set.bytes >= 1000000000 ? String ((double) set.bytes / 1e9, 1) + " GB" : String ((set.bytes + 500000) / 1000000) + " MB";
        r.status = (String (set.programs) + " programs, " + size).toStdString();
        r.button = SetDownload::unfinished (set).existsAsFile() ? "CARRY ON" : "DOWNLOAD";
        if (s.phase == Phase::Waiting)
        {
            r.status = "Waiting for its turn";
            r.button = "STOP";
            r.busy = true;
        }
        else if (s.phase == Phase::Downloading)
        {
            auto text = String (s.done / 1000000) + " of " + String (s.total / 1000000) + " MB";
            if (s.secondsLeft >= 5400) text << ", about " << String (s.secondsLeft / 3600.0, 1) << " hours left";
            else if (s.secondsLeft >= 90) text << ", about " << (s.secondsLeft + 30) / 60 << " minutes left";
            else if (s.secondsLeft >= 0) text << (s.secondsLeft >= 60 ? ", about a minute left" : ", less than a minute left");
            r.status = text.toStdString();
            r.progress = s.total > 0 ? (double) s.done / (double) s.total : 0.0;
            r.button = "STOP";
            r.busy = true;
        }
        else if (s.phase == Phase::Checking)
        {
            r.status = "Checking the file ...";
            r.progress = 1.0;
            r.button = {};
            r.busy = true;
        }
        else if (found && have.pack != File())
        {
            r.status = (String (set.programs) + " programs, installed" + (have.own() || have.place.isEmpty() ? String() : " with " + have.place)).toStdString();
            r.button = have.own() ? "REMOVE" : "";
            r.installed = true;
        }
        else if (! set.playable())
        {
            r.status = ("Needs VaporVisor " + set.needs + " or newer").toStdString();
            r.button = {};
        }
        else if (s.phase == Phase::Failed)
        {
            r.status = s.message.toStdString();
            r.problem = true;
            r.button = "TRY AGAIN";
        }
        else if (found) r.status += ". You have the data file; the IR pack loads faster";
        rows.push_back (std::move (r));
    }
    return rows;
}

void VisorEditor::showProblem (const String& message)
{
    if (message.isNotEmpty())
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, kPluginName, message, "OK", this);
}

void VisorEditor::addFiles (const Array<File>& files)
{
    problem = {};
    proc.getShared().getImporter().add (files);
    repaint();
}

bool VisorEditor::isInterestedInFileDrag (const StringArray& files)
{
    return std::any_of (files.begin(), files.end(), [] (const String& f) { return SetFiles::isSetFile (File (f)); });
}

void VisorEditor::filesDropped (const StringArray& files, int, int)
{
    dragOver = false;
    Array<File> list;
    for (const auto& f : files) list.add (File (f));
    addFiles (list);
}

void VisorEditor::followImports()
{
    const auto result = proc.getShared().getImporter().getResult();
    if (result.serial == importsSeen) return;
    importsSeen = result.serial;
    if (! isShowing() && ! result.problems.isEmpty()) return;
    if (! result.setIds.isEmpty())
    {
        gui->closeSetup();
        showProblem (proc.selectSet (result.setIds[result.setIds.size() - 1]));
    }
    if (result.problems.isEmpty()) return;
    if (gui->setupShown()) problem = result.problems.joinIntoString (" ");
    else showProblem (result.problems.joinIntoString ("\n"));
}

bool VisorEditor::option (int which) const
{
    using namespace ambience::GuiOptions;
    if (which == kLowCpu) return proc.isLowCpu();
    if (which == kLargeBlocks) return proc.isLargeBlocks();
    if (which == kWeaveSmooth) return ! proc.isWeaveFast();
    if (which == kWeaveFast) return proc.isWeaveFast();
    if (which == kHalfRate) return proc.isUnderSampling();
    if (which == kLight) return proc.getShared().isLightTheme();
    if (which == kStartCurrent) return proc.getShared().getStartProgramId() == proc.getPresetId();
    if (which == kStartBuiltIn) return proc.getShared().getStartProgramId().isEmpty();
    if (which == kWet) return proc.getShared().isWetByDefault();
    if (which >= kColour0 && which <= kColour0 + ambience::AmbienceGui::kNumAccents) return proc.getShared().getColour() == which - kColour0;
    const int g = which - kKeep0;
    return g >= 0 && g < kNumParamGroups && proc.getShared().isKept ((ParamGroup) g);
}

void VisorEditor::setOption (int which, bool on)
{
    using namespace ambience::GuiOptions;
    if (which == kLowCpu) proc.setLowCpu (on);
    else if (which == kLargeBlocks) proc.setLargeBlock (on ? VisorProcessor::kLargeBlock : 0);
    else if (which == kWeaveSmooth) proc.setWeaveFast (! on);
    else if (which == kWeaveFast) proc.setWeaveFast (on);
    else if (which == kHalfRate) proc.setUnderSampling (on);
    else if (which == kLight) proc.getShared().setLightTheme (on);
    else if (which >= kColour0 && which <= kColour0 + ambience::AmbienceGui::kNumAccents) proc.getShared().setColour (which - kColour0);
    else if (which == kStartCurrent) proc.getShared().setStartProgramId (proc.getPresetId());
    else if (which == kStartBuiltIn) proc.getShared().setStartProgramId ({});
    else if (which == kWet) proc.getShared().setWetByDefault (on);
    else if (const int g = which - kKeep0; g >= 0 && g < kNumParamGroups)
    {
        auto& shared = proc.getShared();
        const auto bit = groupBit ((ParamGroup) g);
        shared.setKeptGroups (on ? (shared.getKeptGroups() | bit) : (shared.getKeptGroups() & ~bit));
    }
    repaint();
}

void VisorEditor::programChanged (int p)
{
    proc.selectProgramIndex (p);
}

void VisorEditor::refreshBank()
{
    buildBank();
    gui->bankChanged();
    gui->setProgram (std::min (bank.numPrograms - 1, proc.getProgramIndex()));
    repaint();
}

void VisorEditor::lockChanged (bool on)
{
    setOption (ambience::GuiOptions::kKeep0 + (int) ParamGroup::Output, on);
    lastLock = on;
}

double VisorEditor::sampleRate() const { return proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0; }

void VisorEditor::setCursorHidden (bool hidden)
{
    if (dragSource == nullptr) return;
    if (hidden)
    {
        hiddenAt = dragSource->getScreenPosition();
        cursorHidden = true;
        dragSource->enableUnboundedMouseMovement (true, false);
        return;
    }
    dragSource->enableUnboundedMouseMovement (false, false);
    if (cursorHidden) dragSource->setScreenPosition (hiddenAt);
    cursorHidden = false;
}

void VisorEditor::requestSize (int w, int h)
{
    const double s = getWidth() / (double) lastDesignW;
    lastDesignW = gui->designWidth();
    applyConstraints();
    setSize ((int) std::lround (w * s), (int) std::lround (h * s));
}

void VisorEditor::timerCallback()
{
    auto& catalog = proc.getShared().getCatalog();
    if (const bool open = gui->setupShown(); open != setupSeen)
    {
        setupSeen = open;
        if (open) catalog.refresh();
    }
    online = catalog.list();
    if (gui->wantsTimer())
    {
        in.now = Time::getMillisecondCounterHiRes() * 0.001;
        in.wheel = 0;
        if (gui->update (in)) repaint();
    }
    bool dirty = false;
    {
        const double rel = std::exp (-(1.0 / 30.0) / 0.35);
        namespace M = ambience::GuiMeters;
        double peaks[M::kMask] = {
            std::max (proc.inMeterL.take(), proc.inMeterR.take()), std::max (proc.outMeterL.take(), proc.outMeterR.take()),
            proc.earlyMeter.take(), proc.lateMeter.take(), proc.vlfMeter.take() };
        for (int r = 0; r < 6; ++r)
        {
            peaks[M::kOutRow0 + r] = proc.outRowMeter[(size_t) r].take();
            peaks[M::kInRow0 + r] = proc.inRowMeter[(size_t) r].take();
        }
        const float gr = proc.takeDuckReductionDb() / 30.0f;
        meters[M::kGr] = gr > 1e-3f ? std::min (1.0f, std::max (gr, (float) (meters[M::kGr] * rel))) : meters[M::kGr] * (float) rel;
        if (meters[M::kGr] < 1e-3f) meters[M::kGr] = 0.0f;
        meters[M::kMask] = (float) proc.rowMask.load();
        meters[M::kChannels] = (float) proc.outputChannels.load();
        for (int m = 0; m < M::kMask; ++m)
        {
            const float t = meterPos (peaks[m]), cur = meters[(size_t) m];
            meters[(size_t) m] = t > cur ? t : (float) (cur * rel + t * (1.0 - rel));
            if (meters[(size_t) m] < 1e-4f) meters[(size_t) m] = 0.0f;
        }
    }
    followImports();
    if (proc.library() != shown || proc.getSetId() != shownSetId || proc.getShared().getSets().revision() != setsSeen)
    {
        const bool none = sets.empty();
        refreshBank();
        if (none && ! sets.empty()) gui->closeSetup();
        dirty = true;
    }
    if (const auto said = notice(); said != lastNotice) { lastNotice = said; dirty = true; }
    if (bank.numPrograms > 0)
    {
        const int idx = std::min (bank.numPrograms - 1, proc.getProgramIndex());
        if (idx != gui->program()) { gui->setProgram (idx); dirty = true; }
    }
    if (const bool light = proc.getShared().isLightTheme(); light != lastLight) { lastLight = light; dirty = true; }
    if (const int colour = proc.getShared().getColour(); colour != lastColour) { lastColour = colour; dirty = true; }
    const bool lockNow = proc.getShared().isKept (ParamGroup::Output);
    if (lockNow != lastLock || lockNow != gui->locked())
    {
        lastLock = lockNow;
        gui->setLock (lockNow);
        dirty = true;
    }
    for (int k = 0; k < (int) lastSeen.size(); ++k)
    {
        const float v = param (k);
        if (v != lastSeen[(size_t) k]) { lastSeen[(size_t) k] = v; dirty = true; }
    }
    if (dirty) repaint();
}

bool VisorEditor::showMenu (const std::vector<ambience::MenuItem>& items, double x, double y, double w, double h,
                              std::function<void (int)> done)
{
    uint32_t bg, fg, hiBg, hiFg, head;
    gui->menuColours (bg, fg, hiBg, hiFg, head);
    menuLook.setColour (PopupMenu::backgroundColourId, Colour (bg));
    menuLook.setColour (PopupMenu::textColourId, Colour (fg));
    menuLook.setColour (PopupMenu::highlightedBackgroundColourId, Colour (hiBg));
    menuLook.setColour (PopupMenu::highlightedTextColourId, Colour (hiFg));
    menuLook.setColour (PopupMenu::headerTextColourId, Colour (head));
    std::function<PopupMenu (const std::vector<ambience::MenuItem>&)> build = [&] (const std::vector<ambience::MenuItem>& list) {
        PopupMenu m;
        m.setLookAndFeel (&menuLook);
        for (const auto& it : list)
        {
            if (it.newColumn) m.addColumnBreak();
            if (it.header) m.addSectionHeader (it.text);
            else if (! it.children.empty()) m.addSubMenu (it.text, build (it.children));
            else m.addItem (it.id, it.text, true, it.checked);
        }
        return m;
    };
    auto m = build (items);
    x /= pixScale; y /= pixScale; w /= pixScale; h /= pixScale;
    const auto area = localAreaToGlobal (Rectangle<int> ((int) x, (int) y, std::max (1, (int) w), std::max (1, (int) h)));
    Component::SafePointer<VisorEditor> self (this);
    m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (area).withMinimumWidth ((int) w)
                         .withPreferredPopupDirection (PopupMenu::Options::PopupDirection::downwards),
                     [self, done] (int id) {
                         if (self == nullptr) return;
                         if (done) done (id);
                         self->repaint();
                     });
    return true;
}
}
