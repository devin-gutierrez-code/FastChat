// New conversation: a name (optional), chat or code, the folder for code, and
// the model (the default unless changed).

#include "ui/dialogs.h"
#include "ui/ui_util.h"
#include "core/platform.h"
#include "core/providers/provider.h"
#include "core/util.h"

#include <wx/dirdlg.h>
#include <wx/filename.h>

namespace {

bool ConfirmWorkspace(wxWindow* parent, const std::string& path, bool create) {
    if (path.empty() || !wxFileName::DirName(U(path)).IsAbsolute()) {
        ShowError(parent, "Enter the full path to a workspace folder.");
        return false;
    }
    if (wxFileName::DirExists(U(path))) return true;
    if (!create) {
        ShowError(parent, "Choose an existing workspace before looking for sessions.");
        return false;
    }
    if (!AskYesNo(parent, "Create the workspace folder " + U(path) + "?", "New workspace")) return false;
    if (wxFileName::Mkdir(U(path), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) return true;
    ShowError(parent, "Could not create " + U(path) + ".");
    return false;
}

int PickCodexSession(wxWindow* parent, const std::vector<std::pair<std::string, std::string>>& sessions) {
    wxDialog dialog(parent, wxID_ANY, "Codex sessions", wxDefaultPosition, wxSize(680, 430),
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* search = new wxTextCtrl(&dialog, wxID_ANY);
    layout->Add(LabeledRow(&dialog, "&Search sessions:", search), 0, wxEXPAND | wxALL, 8);
    auto* list = new wxListBox(&dialog, wxID_ANY);
    list->SetName("Matching Codex sessions");
    layout->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
    layout->Add(dialog.CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 8);
    dialog.SetSizer(layout);
    auto* preview = static_cast<wxButton*>(dialog.FindWindow(wxID_OK));
    preview->SetLabel("&Preview session");
    std::vector<int> matches;
    auto update = [&] {
        const wxString query = search->GetValue().Lower();
        matches.clear();
        list->Clear();
        for (size_t i = 0; i < sessions.size(); ++i) {
            const wxString label = U(sessions[i].second);
            if (!query.empty() && !label.Lower().Contains(query)) continue;
            matches.push_back(static_cast<int>(i));
            list->Append(label);
        }
        if (!matches.empty()) list->SetSelection(0);
        preview->Enable(!matches.empty());
    };
    search->Bind(wxEVT_TEXT, [&](wxCommandEvent&) { update(); });
    list->Bind(wxEVT_LISTBOX_DCLICK, [&](wxCommandEvent&) { if (list->GetSelection() >= 0) dialog.EndModal(wxID_OK); });
    update();
    search->SetFocus();
    if (dialog.ShowModal() != wxID_OK || list->GetSelection() < 0) return -1;
    return matches[list->GetSelection()];
}

class CodexWorkspaceDialog : public wxDialog {
public:
    CodexWorkspaceDialog(wxWindow* parent, ProviderConfig provider, const std::string& folder, bool allowReadOnly)
        : wxDialog(parent, wxID_ANY, "Codex workspace"), m_provider(std::move(provider)) {
        auto* layout = new wxBoxSizer(wxVERTICAL);
        m_workspaces = new wxChoice(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(400, -1)));
        m_workspaces->Append("Loading workspaces...");
        m_workspaces->SetSelection(0);
        m_workspaces->Disable();
        layout->Add(LabeledRow(this, "&Existing workspace:", m_workspaces), 0, wxEXPAND | wxALL, 8);
        m_folder = new wxTextCtrl(this, wxID_ANY, U(folder));
        layout->Add(LabeledRow(this, "&Workspace folder:", m_folder), 0, wxEXPAND | wxALL, 8);
        m_workspaces->Bind(wxEVT_CHOICE, [this](wxCommandEvent& event) {
            const int selected = event.GetSelection();
            if (selected > 0) m_folder->SetValue(U(m_workspacePaths[selected - 1]));
            else m_folder->SetFocus();
        });
        m_folder->Bind(wxEVT_TEXT, [this](wxCommandEvent& event) {
            if (m_workspaces->IsEnabled()) SelectCurrentWorkspace();
            event.Skip();
        });
        auto* browse = new wxButton(this, wxID_ANY, "&Browse...");
        layout->Add(browse, 0, wxLEFT | wxBOTTOM, 8);
        browse->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            const auto path = Folder();
            wxDirDialog picker(this, "Choose a workspace folder", wxFileName::DirExists(U(path)) ? U(path) : U(GetHomeDir()),
                               wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
            if (picker.ShowModal() == wxID_OK) m_folder->SetValue(picker.GetPath());
        });
        m_all = new wxCheckBox(this, wxID_ANY, "Include sessions from &other workspaces");
        layout->Add(m_all, 0, wxLEFT | wxBOTTOM, 8);
#ifdef _WIN32
        m_sandbox = new wxButton(this, wxID_ANY, "Check Windows &sandbox...");
        layout->Add(m_sandbox, 0, wxLEFT | wxBOTTOM, 8);
        m_sandbox->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { CheckSandbox(false); });
#endif
        auto* buttons = new wxBoxSizer(wxHORIZONTAL);
        auto* fresh = new wxButton(this, wxID_ANY, "Start a &new session");
        m_continue = new wxButton(this, wxID_ANY, "Continue an &existing session...");
        buttons->Add(fresh, 0, wxRIGHT, 6);
        buttons->Add(m_continue, 0, wxRIGHT, 6);
        buttons->Add(new wxButton(this, wxID_CANCEL, "&Cancel"));
        layout->Add(buttons, 0, wxALL, 8);
        if (allowReadOnly) {
            auto* readOnly = new wxButton(this, wxID_ANY, "Start a &read-only chat without a workspace");
            layout->Add(readOnly, 0, wxLEFT | wxBOTTOM, 8);
            readOnly->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_NO); });
        }
        fresh->SetDefault();
        fresh->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (ConfirmWorkspace(this, Folder(), true)) EndModal(wxID_OK);
        });
        m_continue->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ChooseSession(); });
        SetSizerAndFit(layout);
        m_folder->SetFocus();
        LoadWorkspaces();
    }

    std::string Folder() const {
        return ResolveFolder(S(m_folder->GetValue()), AppSettings().general.codeFolder, GetHomeDir());
    }
    const std::string& Session() const { return m_session; }

private:
    void SelectCurrentWorkspace() {
        const wxFileName current = wxFileName::DirName(U(Folder()));
        m_workspaces->SetSelection(0);
        for (size_t i = 0; i < m_workspacePaths.size(); ++i) {
            if (current.SameAs(wxFileName::DirName(U(m_workspacePaths[i])))) {
                m_workspaces->SetSelection(static_cast<int>(i + 1));
                break;
            }
        }
    }

    void LoadWorkspaces() {
        using Result = std::pair<std::vector<std::string>, std::string>;
        RunInBackground<Result>(this, [provider = m_provider]() {
            Result result;
            result.first = ListCodexWorkspaces(provider, result.second);
            return result;
        }, [this](Result result) {
            m_workspacePaths = std::move(result.first);
            m_workspaces->Clear();
            if (m_workspacePaths.empty()) {
                m_workspaces->Append(result.second.empty() ? "No saved workspaces" : "Could not load workspaces");
                m_workspaces->SetSelection(0);
                return;
            }
            m_workspaces->Append("Enter or browse for a folder");
            for (const auto& path : m_workspacePaths) m_workspaces->Append(U(path));
            SelectCurrentWorkspace();
            m_workspaces->Enable();
        });
    }

#ifdef _WIN32
    void CheckSandbox(bool setup) {
        std::string folder = Folder();
        if (!wxFileName::DirExists(U(folder))) folder.clear();
        m_sandbox->Disable();
        m_sandbox->SetLabel(setup ? "Setting up Windows sandbox..." : "Checking Windows sandbox...");
        RunInBackground<CodexSandboxReport>(this, [provider = m_provider, folder, setup]() {
            return CheckCodexSandbox(provider, folder, setup);
        }, [this, setup](CodexSandboxReport report) {
            m_sandbox->SetLabel("Check Windows &sandbox...");
            m_sandbox->Enable();
            ShowTextDialog(this, "Codex Windows sandbox", U(report.details));
            if (!setup && report.needsSetup &&
                AskYesNo(this, "Run Codex's elevated sandbox setup now? Windows may ask for administrator approval.",
                         "Set up Windows sandbox")) {
                CheckSandbox(true);
            } else {
                m_sandbox->SetFocus();
            }
        });
    }
#endif

    void ChooseSession() {
        const std::string folder = Folder();
        if (!ConfirmWorkspace(this, folder, false)) return;
        const bool workspaceOnly = !m_all->GetValue();
        m_continue->Disable();
        using Sessions = std::vector<std::pair<std::string, std::string>>;
        using Result = std::pair<Sessions, std::string>;
        RunInBackground<Result>(this, [provider = m_provider, folder, workspaceOnly]() {
            Result result;
            result.first = ListCodexSessions(provider, folder, workspaceOnly, result.second);
            return result;
        }, [this, folder](Result result) {
            m_continue->Enable();
            if (Folder() != folder) return;
            if (!result.second.empty() || result.first.empty()) {
                ShowError(this, result.second.empty() ? wxString("No matching Codex sessions.") : U(result.second));
                m_continue->SetFocus();
                return;
            }
            const int selected = PickCodexSession(this, result.first);
            if (selected >= 0) {
                const auto& [id, title] = result.first[selected];
                PreviewSession(folder, id, title);
            }
        });
    }

    void PreviewSession(const std::string& folder, const std::string& id, const std::string& title) {
        m_continue->Disable();
        using Preview = std::pair<std::string, std::string>;
        RunInBackground<Preview>(this, [provider = m_provider, folder, id]() {
            Preview result;
            result.first = PreviewCodexSession(provider, folder, id, result.second);
            return result;
        }, [this, folder, id, title](Preview result) {
            m_continue->Enable();
            if (Folder() != folder) return;
            if (!result.second.empty()) {
                ShowError(this, "Could not load the session preview. " + U(result.second));
            } else {
                ShowTextDialog(this, "Codex session preview", U(title + "\n\n" +
                    (result.first.empty() ? "No recent messages to preview." : result.first)));
            }
            if (AskYesNo(this, "Continue from " + U(title) + "?", "Continue Codex session")) {
                m_session = id;
                EndModal(wxID_OK);
            }
        });
    }

    ProviderConfig m_provider;
    wxChoice* m_workspaces;
    std::vector<std::string> m_workspacePaths;
    wxTextCtrl* m_folder;
    wxCheckBox* m_all;
    wxButton* m_continue;
#ifdef _WIN32
    wxButton* m_sandbox;
#endif
    std::string m_session;
};

class NewConversationDialog : public wxDialog {
public:
    explicit NewConversationDialog(wxWindow* parent)
        : wxDialog(parent, wxID_ANY, "New conversation", wxDefaultPosition, wxSize(560, -1)) {
        auto* sizer = new wxBoxSizer(wxVERTICAL);

        m_name = new wxTextCtrl(this, wxID_ANY);
        m_name->SetHint("Leave empty to name it automatically");
        sizer->Add(LabeledRow(this, "&Name:", m_name), 0, wxEXPAND | wxALL, 8);

        wxString types[] = {"&Chat", "C&ode (work on files in a folder)", "Com&puter use (operate this computer)"};
        m_type = new wxRadioBox(this, wxID_ANY, "Type", wxDefaultPosition, wxDefaultSize, 3, types, 1, wxRA_SPECIFY_COLS);
        sizer->Add(m_type, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);

        auto* folderRow = new wxBoxSizer(wxHORIZONTAL);
        m_folderLabel = new wxStaticText(this, wxID_ANY, "&Folder:");
        // Code conversations start in the base folder from the settings, where a
        // project's name is enough.
        const std::string& base = AppSettings().general.codeFolder;
        m_folder = new wxTextCtrl(this, wxID_ANY, U(base));
        if (!base.empty()) m_folder->SetHint("A project's name in " + U(base) + ", or any folder");
        m_browse = new wxButton(this, wxID_ANY, "&Browse...");
        folderRow->Add(m_folderLabel, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        folderRow->Add(m_folder, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        folderRow->Add(m_browse, 0, wxALIGN_CENTER_VERTICAL);
        sizer->Add(folderRow, 0, wxEXPAND | wxALL, 8);

        auto* modelRow = new wxBoxSizer(wxHORIZONTAL);
        m_modelLabel = new wxStaticText(this, wxID_ANY, "");
        auto* change = new wxButton(this, wxID_ANY, "Change &model...");
        modelRow->Add(m_modelLabel, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        modelRow->Add(change, 0, wxALIGN_CENTER_VERTICAL);
        sizer->Add(modelRow, 0, wxEXPAND | wxALL, 8);

        auto* buttons = CreateStdDialogButtonSizer(wxOK | wxCANCEL);
        sizer->Add(buttons, 0, wxEXPAND | wxALL, 8);
        SetSizerAndFit(sizer);
        SetSize(wxSize(560, -1));

        m_type->Bind(wxEVT_RADIOBOX, [this](wxCommandEvent&) { UpdateEnabled(); });
        m_browse->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            Browse(UsesCodex() ? "Choose a Codex workspace" : "Choose the project folder");
        });
        change->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            std::string p = m_providerId, m = m_model;
            if (PickModel(this, p, m, true)) {
                m_providerId = p;
                m_model = m;
                UpdateEnabled();
                UpdateModelLabel();
            }
        });
        Bind(wxEVT_BUTTON, &NewConversationDialog::OnOk, this, wxID_OK);
        UpdateEnabled();
        UpdateModelLabel();
        m_name->SetFocus();
    }

    NewConversationChoice Choice() const {
        NewConversationChoice c;
        c.title = S(m_name->GetValue());
        int sel = m_type->GetSelection();
        c.type = sel == 1 ? ConversationType::Code : sel == 2 ? ConversationType::Computer : ConversationType::Chat;
        c.folder = c.type == ConversationType::Code ? Folder() : std::string();
        c.providerId = m_providerId;
        c.model = m_model;
        c.codexSourceThread = m_codexSourceThread;
        return c;
    }

private:
    const ProviderConfig* CodexConfig() const {
        const auto& settings = AppSettings();
        const auto* provider = m_providerId.empty() ? settings.DefaultProvider() : settings.FindProvider(m_providerId);
        return m_type->GetSelection() != 2 && provider && provider->kind == "codex" ? provider : nullptr;
    }
    bool UsesCodex() const { return CodexConfig() != nullptr; }

    void UpdateEnabled() {
        bool codex = UsesCodex();
        bool workspace = codex || m_type->GetSelection() == 1;
        m_folderLabel->SetLabel(codex ? "&Workspace:" : "&Folder:");
        m_folderLabel->Enable(workspace);
        m_folder->Enable(workspace);
        m_browse->Enable(workspace);
        Layout();
    }

    void UpdateModelLabel() {
        if (m_providerId.empty()) {
            const ProviderConfig* p = AppSettings().DefaultProvider();
            std::string model = AppSettings().general.defaultModel;
            if (p && model.empty()) model = CreateDefaultModelName(*p);
            m_modelLabel->SetLabel(p ? "Model: " + U(ModelDisplayName(p->id, model)) + " on " + U(p->name) + " (default)"
                                     : wxString("Model: none yet - add a provider in Settings"));
        } else {
            const ProviderConfig* p = AppSettings().FindProvider(m_providerId);
            m_modelLabel->SetLabel("Model: " + U(ModelDisplayName(m_providerId, m_model)) + (p ? " on " + U(p->name) : wxString()));
        }
        Layout();
    }

    static std::string CreateDefaultModelName(const ProviderConfig& p) {
        std::string model = CreateProvider(p)->DefaultModel();
        return model.empty() ? std::string("the provider's default") : model;
    }

    // The folder typed, with a name or relative path inside the base folder.
    std::string Folder() const {
        return ResolveFolder(S(m_folder->GetValue()), AppSettings().general.codeFolder, GetHomeDir());
    }

    bool Browse(const wxString& title) {
        // From the folder typed if it is there, else the base folder, else home.
        std::string start = Folder();
        if (start.empty() || !wxFileName::DirExists(U(start))) start = AppSettings().general.codeFolder;
        if (start.empty() || !wxFileName::DirExists(U(start))) start = GetHomeDir();
        wxDirDialog dlg(this, title, U(start), wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
        if (dlg.ShowModal() != wxID_OK) return false;
        m_folder->SetValue(dlg.GetPath());
        return true;
    }

    void OnOk(wxCommandEvent& e) {
        if (const auto* provider = CodexConfig()) {
            CodexWorkspaceDialog setup(this, *provider, Folder(), m_type->GetSelection() == 0);
            const int answer = setup.ShowModal();
            if (answer == wxID_OK) {
                m_folder->SetValue(U(setup.Folder()));
                m_codexSourceThread = setup.Session();
                m_type->SetSelection(1);
            }
            if (answer == wxID_OK || answer == wxID_NO) e.Skip();
            return;
        }
        if (m_type->GetSelection() == 1) {
            std::string folder = Folder();
            if (folder.empty()) {
                ShowError(this, "Choose a folder for a code conversation.");
                m_folder->SetFocus();
                return;
            }
            wxFileName name = wxFileName::DirName(U(folder));
            if (!name.IsAbsolute()) {
                ShowError(this, "Type the folder's full path, or set a base folder for code conversations in Settings.");
                m_folder->SetFocus();
                return;
            }
            if (!wxFileName::DirExists(U(folder))) {
                // A new project: make its folder.
                if (!AskYesNo(this, U(folder) + " does not exist. Create it?", "New folder")) {
                    m_folder->SetFocus();
                    return;
                }
                if (!wxFileName::Mkdir(U(folder), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) {
                    ShowError(this, "Could not create " + U(folder) + ".");
                    m_folder->SetFocus();
                    return;
                }
            }
        }
        e.Skip();
    }

    wxTextCtrl* m_name;
    wxRadioBox* m_type;
    wxStaticText* m_folderLabel;
    wxTextCtrl* m_folder;
    wxButton* m_browse;
    wxStaticText* m_modelLabel;
    std::string m_providerId;
    std::string m_model;
    std::string m_codexSourceThread;
};

}  // namespace

bool AskNewConversation(wxWindow* parent, NewConversationChoice& out) {
    NewConversationDialog dlg(parent);
    if (dlg.ShowModal() != wxID_OK) return false;
    out = dlg.Choice();
    return true;
}
