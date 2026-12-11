#include "ui/ui_util.h"
#include "core/providers/provider.h"
#include "core/speech.h"

#include <wx/clipbrd.h>
#ifdef __WXOSX__
#include <wx/osx/core/private.h>
#endif
#ifdef __WXGTK__
#include <gtk/gtk.h>
#endif

void PostToUi(std::function<void()> fn) {
    if (wxTheApp) wxTheApp->CallAfter(std::move(fn));
}

bool CopyToClipboard(const std::string& text) {
    wxClipboardLocker locker;
    if (!locker) return false;
    return wxTheClipboard->SetData(new wxTextDataObject(U(text)));
}

bool AskYesNo(wxWindow* parent, const wxString& question, const wxString& title) {
    return wxMessageBox(question, title, wxYES_NO | wxICON_QUESTION, parent) == wxYES;
}

bool IsDeleteKey(int keyCode, int modifiers) {
    if (keyCode == WXK_DELETE || keyCode == WXK_NUMPAD_DELETE) return modifiers == wxMOD_NONE;
#ifdef __WXOSX__
    if (keyCode == WXK_BACK) return modifiers == wxMOD_CMD;
#endif
    return false;
}

void ShowError(wxWindow* parent, const wxString& message, const wxString& title) {
    wxMessageBox(message, title, wxOK | wxICON_ERROR, parent);
}

void LinkLabel(wxStaticText* text, wxWindow* control) {
    // Screen readers name a control after the label just before it in window
    // order, and the control may have been created first. wxWidgets reorders
    // only its own list; on Windows the native order has to move too.
    text->MoveBeforeInTabOrder(control);
#ifdef __WXMSW__
    HWND before = ::GetWindow(static_cast<HWND>(control->GetHWND()), GW_HWNDPREV);
    ::SetWindowPos(static_cast<HWND>(text->GetHWND()), before ? before : HWND_TOP, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#elif defined(__WXOSX__)
    // VoiceOver takes a control's name from the label created just before it,
    // which here is the previous row's: point it at its own.
    if (control->GetPeer() && text->GetLabelPeer()) control->GetPeer()->SetAccessibilityTitleElement(text->GetLabelPeer());
#elif defined(__WXGTK__)
    // GTK names a control after the label whose mnemonic widget it is (Orca
    // reads it), and Alt with the label's letter then moves to it.
    GtkWidget* label = text->GetHandle();
    GtkWidget* target = control->GetConnectWidget();
    if (label && GTK_IS_LABEL(label) && target) gtk_label_set_mnemonic_widget(GTK_LABEL(label), target);
#endif
}

#ifdef __WXGTK__
// The widget in a control that takes the focus: its own, or one inside it (a
// slider's scale, in the box wxWidgets puts around it). Scrolled windows can
// take focus too, but the list or text in them is what is read.
static GtkWidget* FocusTarget(GtkWidget* w) {
    if (!w) return nullptr;
    if (gtk_widget_get_can_focus(w) && !GTK_IS_SCROLLED_WINDOW(w)) return w;
    if (!GTK_IS_CONTAINER(w)) return nullptr;
    GList* children = gtk_container_get_children(GTK_CONTAINER(w));
    GtkWidget* found = nullptr;
    for (GList* c = children; c && !found; c = c->next) found = FocusTarget(GTK_WIDGET(c->data));
    g_list_free(children);
    return found;
}
#endif

void LinkMnemonicLabels(wxWindow* root) {
#ifdef __WXGTK__
    // As on Windows, a label with a mnemonic ("&Conversations") names the
    // control that follows it. wxWidgets links it to the control's outer
    // widget, which for a list box, a multi-line text or a slider is a scrolled
    // window or box around what takes the focus: Orca then finds no name on
    // what has focus. Name that too.
    const wxWindowList& children = root->GetChildren();
    for (auto it = children.begin(); it != children.end(); ++it) {
        auto* text = wxDynamicCast(*it, wxStaticText);
        if (!text) continue;
        wxString mnemonic = text->GetLabel();
        mnemonic.Replace("&&", "");  // a literal ampersand
        if (mnemonic.Find('&') == wxNOT_FOUND) continue;
        GtkWidget* label = text->GetHandle();
        if (!label || !GTK_IS_LABEL(label)) continue;
        GtkWidget* current = gtk_label_get_mnemonic_widget(GTK_LABEL(label));
        for (auto next = std::next(it); next != children.end(); ++next) {
            wxWindow* w = *next;
            if (wxDynamicCast(w, wxStaticText)) break;  // another label comes first: nothing to name
            if (!w->AcceptsFocus() && !w->AcceptsFocusFromKeyboard()) continue;
            GtkWidget* focus = FocusTarget(w->GetConnectWidget());
            if (!focus) focus = FocusTarget(w->GetHandle());
            if (focus && focus != current) {
                // wxWidgets sets the mnemonic again when it builds the tab
                // order, so the name goes on the accessible itself, which stays.
                AtkObject* target = gtk_widget_get_accessible(focus);
                AtkObject* source = gtk_widget_get_accessible(label);
                if (target && source) {
                    atk_object_add_relationship(target, ATK_RELATION_LABELLED_BY, source);
                    atk_object_add_relationship(source, ATK_RELATION_LABEL_FOR, target);
                }
            } else if (focus && !current) {
                gtk_label_set_mnemonic_widget(GTK_LABEL(label), focus);
            }
            break;
        }
    }
    for (wxWindow* child : children) LinkMnemonicLabels(child);
#else
    (void)root;
#endif
}

#ifdef __WXOSX__
// `label` without the mnemonic on a letter the Mac keeps for its own shortcuts
// (unchanged if it has none, or another one).
static wxString WithoutClashingMnemonic(const wxString& label) {
    static const wxString kMacKeys = "acvxzhqw";
    // The mnemonic: the first '&' not doubled ("&&" is a literal ampersand).
    size_t amp = wxString::npos;
    for (size_t i = 0; i + 1 < label.size(); i++) {
        if (label[i] != '&') continue;
        if (label[i + 1] == '&') {
            i++;
            continue;
        }
        amp = i;
        break;
    }
    if (amp == wxString::npos) return label;
    auto clashes = [&](size_t at) { return at < label.size() && kMacKeys.Find(wxString(label[at]).Lower()) != wxNOT_FOUND; };
    // wxWidgets takes the key from the shown text's offset into the whole label,
    // which differs when a "&&" comes first: check that letter too.
    int shown = wxControl::FindAccelIndex(label);
    if (!clashes(amp + 1) && !(shown != wxNOT_FOUND && clashes(static_cast<size_t>(shown) + 1))) return label;
    return label.substr(0, amp) + label.substr(amp + 1);
}
#endif

void DropClashingButtonMnemonics(wxWindow* root) {
#ifdef __WXOSX__
    for (wxWindow* child : root->GetChildren()) {
        if (auto* button = wxDynamicCast(child, wxButton)) {
            wxString label = button->GetLabel();
            wxString fixed = WithoutClashingMnemonic(label);
            if (fixed != label) button->SetLabel(fixed);
        }
        DropClashingButtonMnemonics(child);
    }
#else
    (void)root;
#endif
}

wxBoxSizer* LabeledRow(wxWindow* parent, const wxString& label, wxWindow* control, int proportion) {
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    auto* text = new wxStaticText(parent, wxID_ANY, label);
    LinkLabel(text, control);
    row->Add(text, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    row->Add(control, proportion, wxALIGN_CENTER_VERTICAL);
    return row;
}

wxChoice* MakeTriChoice(wxWindow* parent, bool globalValue) {
    auto* c = new wxChoice(parent, wxID_ANY);
    c->Append(globalValue ? "Default (on)" : "Default (off)");
    c->Append("On");
    c->Append("Off");
    c->SetSelection(0);
    return c;
}

void SetTriChoice(wxChoice* choice, const std::optional<bool>& value) {
    choice->SetSelection(!value ? 0 : (*value ? 1 : 2));
}

std::optional<bool> GetTriChoice(wxChoice* choice) {
    switch (choice->GetSelection()) {
        case 1: return true;
        case 2: return false;
        default: return std::nullopt;
    }
}

const std::vector<std::pair<std::string, wxString>>& EffortChoices() {
    static const std::vector<std::pair<std::string, wxString>> choices = {
        {"", "Model default"}, {"none", "None (least thinking)"}, {"low", "Low"}, {"medium", "Medium"},
        {"high", "High"},      {"xhigh", "Extra high"},           {"max", "Maximum"},
    };
    return choices;
}

wxString EffortName(const std::string& key) {
    for (const auto& [k, label] : EffortChoices()) {
        if (k == key) return label;
    }
    return U(key);
}

void VoiceChoice::Load(const std::string& engine, const std::string& prismBackend, const std::string& want) {
    m_want = want;
    int generation = ++m_generation;
    std::vector<std::string> voices;
    if (Speech::CachedVoices(engine, prismBackend, voices)) {
        Fill(voices);
        return;
    }
    m_loaded = false;
    m_choice->Clear();
    m_choice->Append("Loading voices...");
    m_choice->SetSelection(0);
    m_choice->Disable();
    std::shared_ptr<bool> alive = m_alive;
    Speech::LoadVoices(engine, prismBackend, [this, alive, generation](const std::vector<std::string>& list) {
        PostToUi([this, alive, generation, list]() {
            if (*alive && generation == m_generation) Fill(list);
        });
    });
}

void VoiceChoice::Fill(const std::vector<std::string>& voices) {
    wxArrayString items;
    items.reserve(voices.size() + 1);
    items.Add(m_first);
    int select = 0;
    for (const auto& v : voices) {
        if (v == m_want) select = static_cast<int>(items.size());
        items.Add(U(v));
    }
    // All at once: item by item, hundreds of voices take long to add.
    m_choice->Freeze();
    m_choice->Clear();
    m_choice->Append(items);
    m_choice->SetSelection(select);
    m_choice->Thaw();
    m_choice->Enable(items.size() > 1);
    m_loaded = true;
}

std::string VoiceChoice::Selected() const {
    if (!m_loaded) return m_want;
    return m_choice->GetSelection() > 0 ? S(m_choice->GetStringSelection()) : std::string();
}

std::string ModelDisplayName(const std::string& providerId, const std::string& modelId) {
    if (modelId.empty()) return "no model";
    ModelInfo info;
    if (AppProviderCache().FindModel(providerId, modelId, info) && !info.name.empty()) return info.name;
    return modelId;
}

#ifdef __WXOSX__
namespace {

// A status bar whose fields are texts, which VoiceOver reads, laid over the
// fields wxWidgets would have drawn. Not ellipsized: VoiceOver reads a
// field's whole text even when it is cut off on the screen.
class ReadableStatusBar : public wxStatusBar {
public:
    explicit ReadableStatusBar(wxFrame* frame) : wxStatusBar(frame, wxID_ANY, wxSTB_DEFAULT_STYLE & ~wxSTB_ELLIPSIZE_END) {
        // The texts show the fields; the bar itself draws only its background.
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxPaintDC dc(this);
            dc.SetBackground(wxBrush(GetBackgroundColour()));
            dc.Clear();
        });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            Layout();
            e.Skip();
        });
    }

    void SetFieldsCount(int number = 1, const int* widths = nullptr) override {
        wxStatusBar::SetFieldsCount(number, widths);
        while (static_cast<int>(m_texts.size()) > number) {
            m_texts.back()->Destroy();
            m_texts.pop_back();
        }
        while (static_cast<int>(m_texts.size()) < number) {
            m_texts.push_back(new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE));
        }
        Layout();
    }

    void SetStatusWidths(int n, const int widths[]) override {
        wxStatusBar::SetStatusWidths(n, widths);
        Layout();
    }

    bool Layout() override {
        for (size_t i = 0; i < m_texts.size(); i++) {
            wxRect r;
            if (!GetFieldRect(static_cast<int>(i), r)) continue;
            int h = m_texts[i]->GetBestSize().y;
            m_texts[i]->SetSize(r.x + 2, r.y + std::max(0, (r.height - h) / 2), std::max(0, r.width - 4), h);
        }
        return true;
    }

protected:
    void DoUpdateStatusText(int number) override {
        if (number < 0 || number >= static_cast<int>(m_texts.size())) return;
        wxString text = GetStatusText(number);
        if (m_texts[number]->GetLabel() != text) m_texts[number]->SetLabel(text);
    }

private:
    std::vector<wxStaticText*> m_texts;
};

}  // namespace
#endif

void CreateReadableStatusBar(wxFrame* frame, int fields) {
#ifdef __WXOSX__
    auto* bar = new ReadableStatusBar(frame);
    bar->SetFieldsCount(fields);
    frame->SetStatusBar(bar);
#else
    frame->CreateStatusBar(fields);
#endif
}
