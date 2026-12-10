// A conversation's own settings: model and prompt, speech, and sounds. Anything
// left at "Default" follows the global settings.

#include "ui/dialogs.h"
#include "ui/event_settings_panel.h"
#include "ui/ui_util.h"
#include "core/providers/provider.h"
#include "core/soundpack.h"
#include "core/speech.h"
#include "core/util.h"

#include <algorithm>

#include <wx/dirdlg.h>
#include <wx/choicdlg.h>
#include <wx/filename.h>
#include <wx/notebook.h>
#include <wx/spinctrl.h>

namespace {

class ChatSettingsDialog : public wxDialog {
public:
    ChatSettingsDialog(wxWindow* parent, Conversation& conv)
        : wxDialog(parent, wxID_ANY, "Conversation settings: " + U(conv.title.empty() ? std::string("untitled") : conv.title),
                   wxDefaultPosition, wxSize(760, 620), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
          m_conv(conv), m_work(conv.settings) {
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        m_book = new wxNotebook(this, wxID_ANY);
        m_book->AddPage(BuildModel(), "Model");
        m_book->AddPage(BuildSpeech(), "Speech");
        m_book->AddPage(BuildSounds(), "Sounds and events");
        sizer->Add(m_book, 1, wxEXPAND | wxALL, 8);
        sizer->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 8);
        SetSizer(sizer);
        Bind(wxEVT_BUTTON, &ChatSettingsDialog::OnOk, this, wxID_OK);
    }

private:
    wxWindow* BuildModel() {
        auto* panel = new wxScrolledWindow(m_book);
        panel->SetScrollRate(0, 10);
        auto* s = new wxBoxSizer(wxVERTICAL);

        m_title = new wxTextCtrl(panel, wxID_ANY, U(m_conv.title));
        s->Add(LabeledRow(panel, "&Name:", m_title), 0, wxEXPAND | wxALL, 6);

        auto* modelRow = new wxBoxSizer(wxHORIZONTAL);
        m_modelLabel = new wxStaticText(panel, wxID_ANY, "");
        auto* change = new wxButton(panel, wxID_ANY, "Change &model...");
        modelRow->Add(m_modelLabel, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        modelRow->Add(change, 0);
        s->Add(modelRow, 0, wxEXPAND | wxALL, 6);
        change->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            std::string p = m_work.providerId, m = m_work.model;
            if (PickModel(this, p, m, true)) {
                m_work.providerId = p;
                m_work.model = m;
                UpdateModelLabel();
                if (m_approval) UpdateCommandChoices();
                if (m_chooseCodexSession) {
                    const bool enabled = CodexConfig() && !m_loadingSessions;
                    m_chooseCodexSession->Enable(enabled);
                    m_codexWorkspaceOnly->Enable(enabled);
                }
            }
        });
        UpdateModelLabel();

        m_ownPrompt = new wxCheckBox(panel, wxID_ANY, "Use its own &system prompt");
        m_ownPrompt->SetValue(m_work.systemPrompt.has_value());
        s->Add(m_ownPrompt, 0, wxALL, 6);
        const std::string& globalPrompt = m_conv.type == ConversationType::Code ? AppSettings().general.codeSystemPrompt
                                                                                 : AppSettings().general.chatSystemPrompt;
        s->Add(new wxStaticText(panel, wxID_ANY, "System &prompt:"), 0, wxLEFT | wxRIGHT, 6);
        m_prompt = new wxTextCtrl(panel, wxID_ANY, U(m_work.systemPrompt.value_or(globalPrompt)), wxDefaultPosition,
                                  wxSize(-1, 110), wxTE_MULTILINE);
        s->Add(m_prompt, 0, wxEXPAND | wxALL, 6);
        m_ownPrompt->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { UpdateEnabled(); });

        m_effort = new wxChoice(panel, wxID_ANY);
        for (const auto& [key, label] : EffortChoices()) {
            m_effort->Append(key.empty() ? wxString("Default") : label);
            if (key == m_work.reasoningEffort) m_effort->SetSelection(m_effort->GetCount() - 1);
        }
        if (m_effort->GetSelection() < 0) m_effort->SetSelection(0);
        s->Add(LabeledRow(panel, "Reasoning e&ffort:", m_effort, 0), 0, wxALL, 6);

        m_ownTemp = new wxCheckBox(panel, wxID_ANY, "Set the &temperature (not every model accepts one)");
        m_ownTemp->SetValue(m_work.temperature.has_value());
        s->Add(m_ownTemp, 0, wxALL, 6);
        m_temp = new wxSpinCtrlDouble(panel, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0.0, 2.0,
                                      m_work.temperature.value_or(1.0), 0.05);
        s->Add(LabeledRow(panel, "T&emperature:", m_temp, 0), 0, wxALL, 6);
        m_ownTemp->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { UpdateEnabled(); });

        if (m_conv.type != ConversationType::Computer) {
            m_webTools = MakeTriChoice(panel, AppSettings().general.webTools);
            SetTriChoice(m_webTools, m_work.webTools);
            s->Add(LabeledRow(panel, "&Web search and pages:", m_webTools, 0), 0, wxALL, 6);
        }

        m_maxTokens = new wxSpinCtrl(panel, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0, 1000000,
                                     m_work.maxTokens.value_or(0));
        s->Add(LabeledRow(panel, "Maximum response to&kens (0 for the default):", m_maxTokens, 0), 0, wxALL, 6);

        if (m_conv.type == ConversationType::Code) {
            auto* folderRow = new wxBoxSizer(wxHORIZONTAL);
            folderRow->Add(new wxStaticText(panel, wxID_ANY, "F&older:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
            m_folder = new wxTextCtrl(panel, wxID_ANY, U(m_conv.folder));
            folderRow->Add(m_folder, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
            auto* browse = new wxButton(panel, wxID_ANY, "&Browse...");
            folderRow->Add(browse, 0);
            s->Add(folderRow, 0, wxEXPAND | wxALL, 6);
            browse->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
                wxDirDialog dlg(this, "Choose the project folder", m_folder->GetValue());
                if (dlg.ShowModal() == wxID_OK) m_folder->SetValue(dlg.GetPath());
            });

            auto* historyRow = new wxBoxSizer(wxHORIZONTAL);
            m_codexSource = new wxTextCtrl(panel, wxID_ANY, U(m_work.codexSourceThread));
            historyRow->Add(LabeledRow(panel, "Start from Codex session &ID:", m_codexSource), 1, wxRIGHT, 8);
            m_chooseCodexSession = new wxButton(panel, wxID_ANY, "&Choose session...");
            m_chooseCodexSession->Enable(CodexConfig() != nullptr);
            m_chooseCodexSession->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ChooseCodexSession(); });
            historyRow->Add(m_chooseCodexSession);
            s->Add(historyRow, 0, wxEXPAND | wxALL, 6);
            m_codexWorkspaceOnly = new wxCheckBox(panel, wxID_ANY, "This works&pace only");
            m_codexWorkspaceOnly->SetValue(true);
            m_codexWorkspaceOnly->Enable(CodexConfig() != nullptr);
            s->Add(m_codexWorkspaceOnly, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);

            m_writableFolders = new wxListBox(panel, wxID_ANY, wxDefaultPosition, wxSize(-1, 75));
            for (const auto& path : m_work.codexWritableFolders) m_writableFolders->Append(U(path));
            s->Add(LabeledRow(panel, "Additional Codex &writable folders:", m_writableFolders), 0, wxEXPAND | wxALL, 6);
            auto* buttons = new wxBoxSizer(wxHORIZONTAL);
            auto* add = new wxButton(panel, wxID_ANY, "&Add folder...");
            auto* remove = new wxButton(panel, wxID_ANY, "&Remove folder");
            buttons->Add(add, 0, wxRIGHT, 8);
            buttons->Add(remove);
            s->Add(buttons, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
            remove->Disable();
            m_writableFolders->Bind(wxEVT_LISTBOX, [remove](wxCommandEvent&) { remove->Enable(); });
            add->Bind(wxEVT_BUTTON, [this, remove](wxCommandEvent&) {
                wxDirDialog dlg(this, "Choose a folder Codex can write to", m_folder->GetValue(), wxDD_DIR_MUST_EXIST);
                if (dlg.ShowModal() != wxID_OK) return;
                int index = m_writableFolders->FindString(dlg.GetPath(), true);
                if (index == wxNOT_FOUND) index = m_writableFolders->Append(dlg.GetPath());
                m_writableFolders->SetSelection(index);
                remove->Enable();
            });
            remove->Bind(wxEVT_BUTTON, [this, remove](wxCommandEvent&) {
                int index = m_writableFolders->GetSelection();
                if (index == wxNOT_FOUND) return;
                m_writableFolders->Delete(index);
                if (m_writableFolders->IsEmpty()) {
                    remove->Disable();
                    m_writableFolders->SetFocus();
                } else {
                    m_writableFolders->SetSelection(std::min(index, static_cast<int>(m_writableFolders->GetCount()) - 1));
                }
            });
        }
        if (m_conv.type == ConversationType::Code || m_conv.type == ConversationType::Computer) {
            bool computer = m_conv.type == ConversationType::Computer;
            m_approval = new wxChoice(panel, wxID_ANY);
            UpdateCommandChoices();
            const std::string& a = m_work.commandApproval;
            m_approval->SetSelection(a == "ask" ? 1 : a == "auto" ? 2 : a == "deny" ? 3 :
                                      a == "plan" && m_approval->GetCount() > 4 ? 4 : 0);
            s->Add(LabeledRow(panel, computer ? "&Actions:" : "&Commands:", m_approval, 0), 0, wxALL, 6);
        }
        panel->SetSizer(s);
        UpdateEnabled();
        return panel;
    }

    void UpdateModelLabel() {
        if (m_work.providerId.empty()) {
            m_modelLabel->SetLabel("Model: the default from Settings");
        } else {
            const ProviderConfig* p = AppSettings().FindProvider(m_work.providerId);
            m_modelLabel->SetLabel("Model: " + U(ModelDisplayName(m_work.providerId, m_work.model)) +
                                   (p ? " on " + U(p->name) : wxString(" (provider removed)")));
        }
    }

    void UpdateCommandChoices() {
        int selection = m_approval->GetSelection();
        bool computer = m_conv.type == ConversationType::Computer;
        const auto& settings = AppSettings();
        const auto* provider = m_work.providerId.empty() ? settings.DefaultProvider()
                                                        : settings.FindProvider(m_work.providerId);
        bool codex = !computer && provider && provider->kind == "codex";
        m_approval->Clear();
        m_approval->Append("Default");
        m_approval->Append(computer ? "Ask before each action" : codex ? "Ask for additional access" : "Ask each time");
        m_approval->Append(computer ? "Act without asking" : codex ? "Run in workspace, ask for extra access" : "Run without asking");
        m_approval->Append(computer ? "Only look, never act" : codex ? "Read-only sandbox" : "Never run commands");
        if (codex) m_approval->Append("Plan first (read-only)");
        m_approval->SetSelection(selection >= 0 && static_cast<unsigned>(selection) < m_approval->GetCount() ? selection : 0);
    }

    const ProviderConfig* CodexConfig() const {
        const auto& settings = AppSettings();
        const auto* provider = m_work.providerId.empty() ? settings.DefaultProvider()
                                                        : settings.FindProvider(m_work.providerId);
        return provider && provider->kind == "codex" ? provider : nullptr;
    }

    void ChooseCodexSession() {
        const auto* provider = CodexConfig();
        if (!provider) return;
        wxFileName directory = wxFileName::DirName(m_folder->GetValue());
        if (!directory.DirExists() || !directory.MakeAbsolute()) {
            ShowError(this, "Choose an existing project folder first.");
            return;
        }
        m_loadingSessions = true;
        m_chooseCodexSession->Disable();
        m_codexWorkspaceOnly->Disable();
        const bool workspaceOnly = m_codexWorkspaceOnly->GetValue();
        using Choices = std::pair<std::vector<std::pair<std::string, std::string>>, std::string>;
        RunInBackground<Choices>(this, [config = *provider, folder = S(directory.GetPath()), workspaceOnly]() {
            Choices choices;
            choices.first = ListCodexSessions(config, folder, workspaceOnly, choices.second);
            return choices;
        }, [this, workspaceOnly](Choices choices) {
            m_loadingSessions = false;
            const bool enabled = CodexConfig() != nullptr;
            m_chooseCodexSession->Enable(enabled);
            m_codexWorkspaceOnly->Enable(enabled);
            if (!enabled) return;
            if (!choices.second.empty()) {
                ShowError(this, U(choices.second));
                return;
            }
            if (choices.first.empty()) {
                ShowError(this, workspaceOnly ? "No Codex sessions in this workspace. Clear This workspace only to search all workspaces."
                                              : "Codex reported no local sessions for this account.");
                return;
            }
            wxArrayString labels;
            for (const auto& choice : choices.first) labels.Add(U(choice.second));
            wxSingleChoiceDialog dialog(this, "Choose the history for a new Codex session", "Codex sessions", labels);
            if (dialog.ShowModal() == wxID_OK && dialog.GetSelection() >= 0)
                m_codexSource->SetValue(U(choices.first[dialog.GetSelection()].first));
        });
    }

    void UpdateEnabled() {
        m_prompt->Enable(m_ownPrompt->GetValue());
        m_temp->Enable(m_ownTemp->GetValue());
        if (m_rateOwn) m_rate->Enable(m_rateOwn->GetValue());
    }

    wxWindow* BuildSpeech() {
        auto* panel = new wxScrolledWindow(m_book);
        panel->SetScrollRate(0, 10);
        auto* s = new wxBoxSizer(wxVERTICAL);
        const SpeechSettings& g = AppSettings().speech;
        const SpeechOverrides& o = m_work.speech;

        m_speechOn = MakeTriChoice(panel, g.enabled);
        SetTriChoice(m_speechOn, o.enabled);
        s->Add(LabeledRow(panel, "&Speech:", m_speechOn, 0), 0, wxALL, 6);

        m_speakResponses = new wxChoice(panel, wxID_ANY);
        static const char* kModes[] = {"Off", "When complete", "While they arrive"};
        m_speakResponses->Append(wxString("Default (") + kModes[std::clamp(g.speakResponses, 0, 2)] + ")");
        for (const char* m : kModes) m_speakResponses->Append(m);
        m_speakResponses->SetSelection(o.speakResponses ? *o.speakResponses + 1 : 0);
        s->Add(LabeledRow(panel, "Speak &responses:", m_speakResponses, 0), 0, wxALL, 6);

        m_speakReasoning = MakeTriChoice(panel, g.speakReasoning);
        SetTriChoice(m_speakReasoning, o.speakReasoning);
        s->Add(LabeledRow(panel, "Speak &thinking:", m_speakReasoning, 0), 0, wxALL, 6);

        m_speakToolCalls = MakeTriChoice(panel, g.speakToolCalls);
        SetTriChoice(m_speakToolCalls, o.speakToolCalls);
        s->Add(LabeledRow(panel, "Speak tool calls and c&ommands:", m_speakToolCalls, 0), 0, wxALL, 6);

        m_speakBackground = MakeTriChoice(panel, g.speakInBackground);
        SetTriChoice(m_speakBackground, o.speakInBackground);
        s->Add(LabeledRow(panel, "Speak in the &background:", m_speakBackground, 0), 0, wxALL, 6);

        m_interrupt = MakeTriChoice(panel, g.interrupt);
        SetTriChoice(m_interrupt, o.interrupt);
        s->Add(LabeledRow(panel, "&Interrupt speech:", m_interrupt, 0), 0, wxALL, 6);

        m_voice = new wxChoice(panel, wxID_ANY);
        m_voices = std::make_unique<VoiceChoice>(m_voice, "Default");
        m_voices->Load(g.engine, g.prismBackend, o.voice.value_or(std::string()));
        s->Add(LabeledRow(panel, "&Voice:", m_voice, 0), 0, wxALL, 6);

        m_rateOwn = new wxCheckBox(panel, wxID_ANY, "Its own speech r&ate");
        m_rateOwn->SetValue(o.rate.has_value());
        s->Add(m_rateOwn, 0, wxALL, 6);
        m_rate = new wxSlider(panel, wxID_ANY, o.rate.value_or(g.rate), 0, 100);
        s->Add(LabeledRow(panel, "R&ate:", m_rate), 0, wxEXPAND | wxALL, 6);
        m_rateOwn->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { UpdateEnabled(); });
        panel->SetSizer(s);
        UpdateEnabled();
        return panel;
    }

    wxWindow* BuildSounds() {
        auto* panel = new wxPanel(m_book);
        auto* s = new wxBoxSizer(wxVERTICAL);
        m_soundsOn = MakeTriChoice(panel, AppSettings().sounds.enabled);
        SetTriChoice(m_soundsOn, m_work.soundsEnabled);
        s->Add(LabeledRow(panel, "&Sounds:", m_soundsOn, 0), 0, wxALL, 6);

        // Default (the global pack), None, then every pack.
        m_pack = new wxChoice(panel, wxID_ANY);
        const std::string& global = AppSettings().sounds.pack;
        m_pack->Append(global.empty() ? wxString("Default (none)") : "Default (" + U(global) + ")");
        m_pack->Append("None (built-in tones)");
        for (const auto& p : ListSoundPacks()) m_packNames.push_back(p.name);
        const std::optional<std::string>& own = m_work.soundPack;
        if (own && !own->empty() && std::find(m_packNames.begin(), m_packNames.end(), *own) == m_packNames.end()) {
            m_packNames.push_back(*own);
        }
        for (const auto& n : m_packNames) m_pack->Append(U(n) + (FindSoundPackFolder(n).empty() ? " (not found)" : ""));
        m_pack->SetSelection(0);
        if (own && own->empty()) m_pack->SetSelection(1);
        for (size_t i = 0; own && i < m_packNames.size(); i++) {
            if (m_packNames[i] == *own) m_pack->SetSelection(static_cast<int>(i) + 2);
        }
        s->Add(LabeledRow(panel, "Sound p&ack:", m_pack, 0), 0, wxALL, 6);

        m_events = new EventSettingsPanel(panel, m_work.events);
        s->Add(m_events, 1, wxEXPAND | wxALL, 6);
        panel->SetSizer(s);
        m_events->SetSoundPack(EffectivePack());
        m_pack->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { m_events->SetSoundPack(EffectivePack()); });
        return panel;
    }

    std::optional<std::string> SelectedPack() const {
        int i = m_pack->GetSelection();
        if (i <= 0) return std::nullopt;
        if (i == 1) return std::string();
        return m_packNames[i - 2];
    }

    std::string EffectivePack() const { return SelectedPack().value_or(AppSettings().sounds.pack); }

    void OnOk(wxCommandEvent& e) {
        if (m_folder && !wxFileName::DirExists(m_folder->GetValue())) {
            ShowError(this, "The folder does not exist.");
            m_book->SetSelection(0);
            m_folder->SetFocus();
            return;
        }
        m_conv.title = Trim(S(m_title->GetValue()));
        if (m_ownPrompt->GetValue()) m_work.systemPrompt = S(m_prompt->GetValue());
        else m_work.systemPrompt.reset();
        m_work.reasoningEffort = EffortChoices()[std::max(0, m_effort->GetSelection())].first;
        if (m_ownTemp->GetValue()) m_work.temperature = m_temp->GetValue();
        else m_work.temperature.reset();
        if (m_webTools) m_work.webTools = GetTriChoice(m_webTools);
        if (m_maxTokens->GetValue() > 0) m_work.maxTokens = m_maxTokens->GetValue();
        else m_work.maxTokens.reset();
        if (m_folder) m_conv.folder = S(m_folder->GetValue());
        if (m_codexSource) m_work.codexSourceThread = Trim(S(m_codexSource->GetValue()));
        if (m_writableFolders) {
            m_work.codexWritableFolders.clear();
            for (const auto& path : m_writableFolders->GetStrings()) m_work.codexWritableFolders.push_back(S(path));
        }
        if (m_approval) {
            static const char* kApproval[] = {"", "ask", "auto", "deny", "plan"};
            m_work.commandApproval = kApproval[std::max(0, m_approval->GetSelection())];
        }
        SpeechOverrides& o = m_work.speech;
        o.enabled = GetTriChoice(m_speechOn);
        if (m_speakResponses->GetSelection() > 0) o.speakResponses = m_speakResponses->GetSelection() - 1;
        else o.speakResponses.reset();
        o.speakReasoning = GetTriChoice(m_speakReasoning);
        o.speakToolCalls = GetTriChoice(m_speakToolCalls);
        o.speakInBackground = GetTriChoice(m_speakBackground);
        o.interrupt = GetTriChoice(m_interrupt);
        if (std::string voice = m_voices->Selected(); !voice.empty()) o.voice = voice;
        else o.voice.reset();
        if (m_rateOwn->GetValue()) o.rate = m_rate->GetValue();
        else o.rate.reset();
        m_work.soundsEnabled = GetTriChoice(m_soundsOn);
        m_work.soundPack = SelectedPack();
        m_events->Save();
        m_conv.settings = m_work;
        e.Skip();
    }

    Conversation& m_conv;
    ConversationSettings m_work;
    wxNotebook* m_book;
    wxTextCtrl* m_title;
    wxStaticText* m_modelLabel;
    wxCheckBox* m_ownPrompt;
    wxTextCtrl* m_prompt;
    wxChoice* m_effort;
    wxCheckBox* m_ownTemp;
    wxSpinCtrlDouble* m_temp;
    wxSpinCtrl* m_maxTokens;
    wxChoice* m_webTools = nullptr;
    wxTextCtrl* m_folder = nullptr;
    wxTextCtrl* m_codexSource = nullptr;
    wxButton* m_chooseCodexSession = nullptr;
    wxCheckBox* m_codexWorkspaceOnly = nullptr;
    bool m_loadingSessions = false;
    wxListBox* m_writableFolders = nullptr;
    wxChoice* m_approval = nullptr;
    wxChoice* m_speechOn;
    wxChoice* m_speakResponses;
    wxChoice* m_speakReasoning;
    wxChoice* m_speakToolCalls;
    wxChoice* m_speakBackground;
    wxChoice* m_interrupt;
    wxChoice* m_voice;
    std::unique_ptr<VoiceChoice> m_voices;
    wxCheckBox* m_rateOwn = nullptr;
    wxSlider* m_rate = nullptr;
    wxChoice* m_soundsOn;
    wxChoice* m_pack;
    std::vector<std::string> m_packNames;  // the choice's items after "Default" and "None"
    EventSettingsPanel* m_events;
};

}  // namespace

bool EditConversationSettings(wxWindow* parent, Conversation& conversation) {
    Conversation copy = conversation;
    ChatSettingsDialog dlg(parent, copy);
    if (dlg.ShowModal() != wxID_OK) return false;
    conversation = copy;
    return true;
}
