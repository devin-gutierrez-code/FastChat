#include "ui/conversation_frame.h"
#include "ui/dialogs.h"
#include "ui/main_frame.h"
#include "ui/ui_util.h"
#include "core/database.h"
#include "core/desktop.h"
#include "core/platform.h"
#include "core/soundpack.h"
#include "core/speech.h"
#include "core/util.h"

#include <wx/clipbrd.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/imagpng.h>
#include <wx/mstream.h>
#include <wx/richmsgdlg.h>
#include <wx/weakref.h>

namespace {

enum {
    ID_SEND = wxID_HIGHEST + 100,
    ID_ACTIONS,
    ID_ATTACH,
    ID_STOP,
    ID_CHANGE_MODEL,
    ID_CHAT_SETTINGS,
    ID_GLOBAL_SETTINGS,
    ID_REGENERATE,
    ID_SPEAK_LAST,
    ID_STOP_SPEECH,
    ID_COPY_LAST,
    ID_RENAME,
    ID_INFO,
    ID_EXPORT,
    ID_CLEAR,
    ID_COMPACT,
    ID_ACTIVITY,
    ID_BUFFER_FIRST,
    ID_BUFFER_LAST = ID_BUFFER_FIRST + 20,
    ID_OPEN_FOLDER,
    ID_ACCOUNT,
    ID_CLOSE,
    ID_FOCUS_LIST,
    ID_FOCUS_INPUT,
    ID_EFFORT_FIRST,
    ID_EFFORT_LAST = ID_EFFORT_FIRST + 12,
    ID_MODE_FIRST,
    ID_MODE_LAST = ID_MODE_FIRST + 12,
    ID_NEXT_EFFORT,
    ID_NEXT_MODE,
    // message menu
    ID_MSG_VIEW,
    ID_MSG_COPY,
    ID_MSG_COPY_CODE,
    ID_MSG_SPEAK,
    ID_MSG_THINKING,
    ID_MSG_DETAILS,
    ID_MSG_EDIT,
    ID_MSG_REGENERATE,
    ID_MSG_DELETE,
    ID_MSG_DELETE_AFTER,
};

const size_t kMaxRowChars = 8000;
const int kStopHotkeyId = 0xB0F0;

// The views of the message list, switched with Left and Right. All but the
// full history start at the latest compaction, as the model sees it.
enum Buffer {
    BUF_ALL, BUF_CONVERSATION, BUF_RESPONSES, BUF_YOURS, BUF_THINKING, BUF_TOOLS, BUF_COMMANDS, BUF_NOTES, BUF_HISTORY, BUF_COUNT
};
struct BufferInfo {
    const char* name;
    bool pending;  // shows the reply in progress
    bool queued;   // shows messages waiting to be sent
};
const BufferInfo kBuffers[BUF_COUNT] = {
    {"All", true, true},
    {"Conversation", true, true},
    {"Responses", true, false},
    {"Yours", false, true},
    {"Thinking", false, false},
    {"Tools", false, false},
    {"Commands", false, false},
    {"Errors and notes", false, false},
    {"Full history", true, true},
};

// Tools that run a shell command: FastChat's, and Claude Code's.
bool IsCommandToolName(const std::string& name) {
    return name == "run_command" || name == "Bash" || name == "PowerShell";
}

// Files dropped on the conversation's window are attached to the next message.
class AttachDropTarget : public wxFileDropTarget {
public:
    explicit AttachDropTarget(ConversationFrame* frame) : m_frame(frame) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override {
        m_frame->AttachPaths(files);
        return true;
    }

private:
    ConversationFrame* m_frame;
};

// The summary a coding agent wrote when it compacted, if this is its note.
std::string AgentSummary(const Message& m) {
    if (!IsAgentCompactionNote(m)) return std::string();
    return m.providerData.at("fastchat").value("summary", std::string());
}

#ifdef __WXOSX__
// The Mac shows the active window's menu bar, and a window with none gets the
// main window's: its keys (Delete deletes the selected conversation, Command+I
// imports) then act on the main window. So a conversation has its own, with an
// Edit menu (whose Copy copies the selected message in the list) and the
// window's keys, as on any Mac.
wxMenuBar* MakeMacMenuBar() {
    auto* file = new wxMenu();
    file->Append(ID_ATTACH, "Attach &files...\tCtrl+Shift+F");
    file->Append(ID_EXPORT, "&Export...\tCtrl+E");
    file->AppendSeparator();
    file->Append(ID_CLOSE, "&Close\tCtrl+W");
    // Moved to the application menu by wxWidgets.
    file->Append(wxID_ABOUT, "&About FastChat");
    file->Append(wxID_PREFERENCES, "&Settings...\tCtrl+,");

    auto* edit = new wxMenu();
    edit->Append(wxID_UNDO);
    edit->Append(wxID_REDO);
    edit->AppendSeparator();
    edit->Append(wxID_CUT);
    edit->Append(wxID_COPY);
    edit->Append(wxID_PASTE);
    edit->Append(wxID_SELECTALL);
    edit->AppendSeparator();
    edit->Append(ID_COPY_LAST, "Copy the &last response\tCtrl+Shift+C");

    auto* conv = new wxMenu();
    conv->Append(ID_ACTIONS, "&Actions...");
    conv->AppendSeparator();
    conv->Append(ID_CHANGE_MODEL, "Change &model...\tCtrl+M");
    conv->Append(ID_NEXT_EFFORT, "Next reasoning e&ffort\tCtrl+Shift+E");
    conv->Append(ID_NEXT_MODE, "Next permission mo&de\tCtrl+Shift+M");
    conv->Append(ID_CHAT_SETTINGS, "Conversation &settings...\tCtrl+Shift+,");
    conv->AppendSeparator();
    conv->Append(ID_REGENERATE, "&Regenerate the last response\tCtrl+R");
    conv->Append(ID_COMPACT, "Com&pact the conversation\tCtrl+K");
    conv->Append(ID_ACTIVITY, "Running &tools and agents...\tCtrl+T");
    conv->AppendSeparator();
    conv->Append(ID_SPEAK_LAST, "S&peak the last response\tCtrl+Shift+R");
    conv->Append(ID_STOP_SPEECH, "Stop spea&king\tCtrl+Shift+S");
    conv->AppendSeparator();
    conv->Append(ID_RENAME, "Re&name...\tF2");
    conv->Append(ID_INFO, "&Information...\tCtrl+I");
    conv->Append(ID_ACCOUNT, "A&ccount and credits...\tCtrl+Shift+A");

    auto* bar = new wxMenuBar();
    bar->Append(file, "&File");
    bar->Append(edit, "&Edit");
    bar->Append(conv, "&Conversation");
    return bar;
}
#endif

}  // namespace

ConversationFrame::ConversationFrame(MainFrame* main, const Conversation& conversation)
    : wxFrame(nullptr, wxID_ANY, "", wxDefaultPosition, wxSize(900, 650)), m_main(main), m_conv(conversation),
      m_timer(this),
      m_timesTimer(this) {
    m_runner = std::make_shared<ChatRunner>([](std::function<void()> fn) { PostToUi(std::move(fn)); });
    m_runner->SetListener(this);

    m_panel = new wxPanel(this);
    auto* sizer = new wxBoxSizer(wxVERTICAL);
    m_listLabel = new wxStaticText(m_panel, wxID_ANY, "&Messages: All");
    sizer->Add(m_listLabel, 0, wxLEFT | wxRIGHT | wxTOP, 6);
    m_list = new wxListBox(m_panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, 0, nullptr, wxLB_SINGLE | wxLB_NEEDED_SB);
    sizer->Add(m_list, 3, wxEXPAND | wxALL, 6);
    sizer->Add(new wxStaticText(m_panel, wxID_ANY, "&Write a message"), 0, wxLEFT | wxRIGHT, 6);
    m_input = new wxTextCtrl(m_panel, wxID_ANY, "", wxDefaultPosition, wxSize(-1, 90), wxTE_MULTILINE);
    sizer->Add(m_input, 1, wxEXPAND | wxALL, 6);
    // Files waiting to go with the next message; shown only when there are some.
    m_attachLabel = new wxStaticText(m_panel, wxID_ANY, "Attachme&nts");
    sizer->Add(m_attachLabel, 0, wxLEFT | wxRIGHT, 6);
    m_attachList = new wxListBox(m_panel, wxID_ANY, wxDefaultPosition, wxSize(-1, 60), 0, nullptr, wxLB_SINGLE | wxLB_NEEDED_SB);
    sizer->Add(m_attachList, 0, wxEXPAND | wxALL, 6);
    m_attachLabel->Hide();
    m_attachList->Hide();
    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    m_send = new wxButton(m_panel, ID_SEND, "&Send");
    m_attach = new wxButton(m_panel, ID_ATTACH, "Atta&ch files...");
    m_actions = new wxButton(m_panel, ID_ACTIONS, "&Actions");
    buttons->Add(m_send, 0, wxRIGHT, 6);
    buttons->Add(m_attach, 0, wxRIGHT, 6);
    buttons->Add(m_actions, 0);
    sizer->Add(buttons, 0, wxALL, 6);
    m_panel->SetSizer(sizer);

    CreateReadableStatusBar(this, 5);
    int widths[] = {-3, -3, -3, -4, -2};
    GetStatusBar()->SetStatusWidths(5, widths);

    wxAcceleratorEntry accel[] = {
        {wxACCEL_CTRL, 'M', ID_CHANGE_MODEL},
        {wxACCEL_CTRL | wxACCEL_SHIFT, ',', ID_CHAT_SETTINGS},
        {wxACCEL_CTRL, ',', ID_GLOBAL_SETTINGS},
        {wxACCEL_CTRL, 'R', ID_REGENERATE},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'R', ID_SPEAK_LAST},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'S', ID_STOP_SPEECH},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'C', ID_COPY_LAST},
        {wxACCEL_NORMAL, WXK_F2, ID_RENAME},
        {wxACCEL_CTRL, 'I', ID_INFO},
        {wxACCEL_CTRL, 'E', ID_EXPORT},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'A', ID_ACCOUNT},
        {wxACCEL_CTRL, 'W', ID_CLOSE},
        {wxACCEL_NORMAL, WXK_F6, ID_FOCUS_LIST},
        {wxACCEL_CTRL, 'K', ID_COMPACT},
        {wxACCEL_CTRL, 'T', ID_ACTIVITY},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'F', ID_ATTACH},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'E', ID_NEXT_EFFORT},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'M', ID_NEXT_MODE},
    };
    SetAcceleratorTable(wxAcceleratorTable(static_cast<int>(sizeof(accel) / sizeof(accel[0])), accel));
#ifdef __WXOSX__
    SetMenuBar(MakeMacMenuBar());
#endif

    Bind(wxEVT_MENU, &ConversationFrame::OnCommand, this);
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Send(); }, ID_SEND);
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ChooseAttachments(); }, ID_ATTACH);
    // Files dropped on the window are attached.
    for (wxWindow* w : std::initializer_list<wxWindow*>{m_panel, m_input, m_list, m_attachList}) {
        w->SetDropTarget(new AttachDropTarget(this));
    }
    m_attachList->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        if (IsDeleteKey(e.GetKeyCode(), e.GetModifiers()) && m_attachList->GetSelection() >= 0) {
            RemoveAttachment(m_attachList->GetSelection());
            return;
        }
        e.Skip();
    });
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ShowActions(); }, ID_ACTIONS);
    Bind(wxEVT_CHAR_HOOK, &ConversationFrame::OnCharHook, this);
    Bind(wxEVT_CLOSE_WINDOW, &ConversationFrame::OnClose, this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent& e) {
        if (&e.GetTimer() == &m_timesTimer) RefreshTimes();
        else SetPendingRow(false);
    });
    m_timesTimer.Start(30000);
#ifndef __WXGTK__
    Bind(wxEVT_HOTKEY, [this](wxKeyEvent&) { Stop(); }, kStopHotkeyId);
#endif

    m_input->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        int key = e.GetKeyCode();
        // Pasting an image or copied files attaches them; text pastes as text.
        if (key == 'V' && e.GetModifiers() == wxMOD_CONTROL && PasteAttachments()) return;
        if (key == WXK_RETURN || key == WXK_NUMPAD_ENTER) {
            bool enterSends = AppSettings().general.enterSends;
            if (e.ControlDown() || (enterSends && !e.ShiftDown() && !e.AltDown())) {
                Send();
                return;
            }
        }
        e.Skip();
    });
    m_list->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        int key = e.GetKeyCode();
        int index = SelectedMessage();
        bool del = IsDeleteKey(key, e.GetModifiers() & ~wxMOD_SHIFT);
        if (del && index >= 0) {
            DeleteMessage(index, e.ShiftDown());
            return;
        }
        if (del && TakeBackQueued(m_list->GetSelection())) return;
        if ((key == WXK_LEFT || key == WXK_RIGHT) && !e.HasAnyModifiers()) {
            SwitchBuffer(m_buffer + (key == WXK_RIGHT ? 1 : -1));
            return;
        }
        if ((key == WXK_RETURN || key == WXK_NUMPAD_ENTER) && index >= 0) {
            ViewMessage(index);
            return;
        }
        if (key == 'C' && e.ControlDown() && !e.ShiftDown() && index >= 0) {
            CopyMessage(index);
            return;
        }
        e.Skip();
    });
    m_list->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) {
        if (SelectedMessage() >= 0) ViewMessage(SelectedMessage());
    });
    m_list->Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent&) { ShowMessageMenu(); });

    m_messages = AppDatabase().LoadMessages(m_conv.id);
    FillList(static_cast<int>(m_messages.size()) - 1);
    UpdateTitle();
    m_statusText = "Ready";
    UpdateStatusBar();

    if (auto it = AppSettings().windowState.find("conversation"); it != AppSettings().windowState.end()) {
        const json& w = *it;
        if (w.contains("w") && w.contains("h")) SetSize(wxSize(w.value("w", 900), w.value("h", 650)));
    }
    EventContext ctx = MakeContext();
    NotifyEvent(EventId::ConversationOpened, ctx, &m_conv.settings);
    m_input->SetFocus();
}

ConversationFrame::~ConversationFrame() {
    m_runner->SetListener(nullptr);
    m_runner->Stop();
}

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------

std::string ConversationFrame::AssistantName(const Message& m) const {
    std::string name = ModelDisplayName(m.providerId, m.model);
    return name.empty() ? std::string("Assistant") : name;
}

// The assistant turn that asked for this tool result.
const Message* ConversationFrame::CallerOf(int index) const {
    const std::string& id = m_messages[index].toolCallId;
    for (int i = index - 1; i >= 0; i--) {
        if (m_messages[i].role != Role::Assistant) continue;
        for (const auto& c : m_messages[i].toolCalls) {
            if (c.id == id) return &m_messages[i];
        }
        if (m_messages[i].toolCalls.empty()) break;
    }
    return nullptr;
}

std::string ConversationFrame::CommandOf(int index) const {
    if (const Message* caller = CallerOf(index)) {
        for (const auto& c : caller->toolCalls) {
            if (c.id == m_messages[index].toolCallId) {
                json args = ArgumentsToObject(c.arguments);
                if (args.contains("command") && args["command"].is_string()) return args["command"].get<std::string>();
            }
        }
    }
    return std::string();
}

// A turn that only calls tools has no row of its own: its tool results show
// what it did.
bool ConversationFrame::ShowsRow(int index) const {
    const Message& m = m_messages[index];
    if (m_buffer != BUF_HISTORY && BeforeCompaction(index)) return false;
    bool note = GetNoteKind(m) != NoteKind::None || m.role == Role::System;
    bool reply = m.role == Role::Assistant && !note && (!Trim(m.content).empty() || m.stopReason == "cancelled");
    bool compaction = GetNoteKind(m) == NoteKind::Compaction || IsAgentCompactionNote(m);
    switch (m_buffer) {
        case BUF_CONVERSATION: return m.role == Role::User || reply || compaction;
        case BUF_RESPONSES: return reply;
        case BUF_YOURS: return m.role == Role::User;
        case BUF_THINKING: return m.role == Role::Assistant && !Trim(m.reasoning).empty();
        case BUF_TOOLS: return m.role == Role::Tool;
        case BUF_COMMANDS: return m.role == Role::Tool && IsCommandToolName(m.toolName);
        case BUF_NOTES: return note;
        default:
            return !(m.role == Role::Assistant && Trim(m.content).empty() && !m.toolCalls.empty() && m.stopReason != "cancelled");
    }
}

bool ConversationFrame::BeforeCompaction(int index) const {
    return index < static_cast<int>(m_beforeCompaction.size()) && m_beforeCompaction[index];
}

bool ConversationFrame::PendingShown() const {
    return kBuffers[m_buffer].pending;
}

bool ConversationFrame::QueuedShown() const {
    return kBuffers[m_buffer].queued;
}

int ConversationFrame::QueuedStart() const {
    return static_cast<int>(m_rows.size()) + (m_pendingRow ? 1 : 0);
}

void ConversationFrame::SwitchBuffer(int to) {
    // Stay on the same message when it is in the new buffer, else the one before.
    int message = SelectedMessage();
    if (message < 0) message = static_cast<int>(m_messages.size()) - 1;
    m_buffer = (to % BUF_COUNT + BUF_COUNT) % BUF_COUNT;
    FillList(message);
    if (m_list->GetSelection() < 0 && m_list->GetCount() > 0) m_list->SetSelection(0);
    wxString name = kBuffers[m_buffer].name;
    m_listLabel->SetLabel("&Messages: " + name);
    size_t count = m_rows.size();
    std::string said = std::string(kBuffers[m_buffer].name) + ", " +
                       (count == 0 ? std::string("empty") : std::to_string(count) + (count == 1 ? " item" : " items"));
    int row = m_list->GetSelection();
    if (row >= 0) said += ". " + S(m_list->GetString(static_cast<unsigned>(row)));
    AppSpeech().Announce(said);
    SetStatus("Showing " + name);
}

wxString ConversationFrame::RowText(int index) const {
    const Message& m = m_messages[index];
    std::string text;
    switch (m.role) {
        case Role::User:
            text = "You: " + OneLine(m.content) + AttachmentsSuffix(m);
            break;
        case Role::System:
            switch (GetNoteKind(m)) {
                case NoteKind::Error: text = "Error: " + OneLine(m.content); break;
                case NoteKind::Note: {
                    text = OneLine(m.content);
                    std::string summary = AgentSummary(m);
                    if (!summary.empty()) text += ". Summary: " + OneLine(summary, 300);
                    break;
                }
                case NoteKind::Compaction: {
                    int count = m.providerData["fastchat"].value("count", 0);
                    text = "Summary of the " + std::to_string(count) + " earlier messages, which are no longer sent: " +
                           OneLine(m.content.substr(std::min<size_t>(m.content.size(), 36)), 300);
                    break;
                }
                default: text = "System: " + OneLine(m.content); break;
            }
            break;
        case Role::Assistant:
            if (m_buffer == BUF_THINKING) {
                text = AssistantName(m) + " thought: " + OneLine(m.reasoning);
                break;
            }
            text = AssistantName(m) + ": ";
            if (!m.content.empty()) text += OneLine(m.content);
            else if (!m.reasoning.empty()) text += "(thinking only) " + OneLine(m.reasoning);
            if (m.stopReason == "cancelled") text += " (stopped)";
            break;
        case Role::Tool: {
            std::string command = IsCommandToolName(m.toolName) ? CommandOf(index) : std::string();
            if (!command.empty()) {
                // "Command: cmake --build build, exit code 0", from the output's last line.
                text = "Command: " + OneLine(command);
                size_t pos = m.content.rfind("Exit code: ");
                if (pos != std::string::npos) text += ", exit code " + Trim(m.content.substr(pos + 11));
                if (m.content.find("(The command was stopped after") != std::string::npos) text += ", timed out";
                else if (m.content.find("(The command was stopped by the user.)") != std::string::npos) text += ", stopped";
                else if (pos == std::string::npos && m.toolError) text += ": " + OneLine(m.content, 200);
            } else if (IsComputerTool(m.toolName)) {
                // Computer use: the action itself reads as the row ("Pressed Save button").
                text = (m.reasoning.empty() ? m.toolName : m.reasoning) + (m.toolError ? " (failed)" : "");
                if (!m.images.empty()) text += ", with a screenshot";
            } else {
                text = "Tool: " + (m.reasoning.empty() ? m.toolName : m.reasoning) + (m.toolError ? " (failed)" : "");
            }
            break;
        }
    }
    if (text.size() > kMaxRowChars) text = TruncateUtf8(text, kMaxRowChars) + "...";
    // When it was, last, so the row starts with what it says.
    const std::string& times = AppSettings().general.messageTimes;
    if (m.createdAt > 0 && times != "none") {
        text += ", " + (times == "absolute" ? FormatClockTime(m.createdAt, NowSeconds()) : FormatAgo(m.createdAt, NowSeconds()));
    }
    return U(text);
}

void ConversationFrame::RefreshTimes() {
    // "5 minutes ago" moves on. The row being read is left alone (changing it
    // would make the screen reader read it again); it catches up once left.
    if (AppSettings().general.messageTimes != "relative") return;
    int selected = m_list->HasFocus() ? m_list->GetSelection() : -1;
    bool frozen = false;
    for (int row = 0; row < static_cast<int>(m_rows.size()) && row < static_cast<int>(m_list->GetCount()); row++) {
        if (row == selected) continue;
        wxString text = RowText(m_rows[row]);
        if (text == m_list->GetString(static_cast<unsigned>(row))) continue;
        if (!frozen) {
            m_list->Freeze();
            frozen = true;
        }
        m_list->SetString(static_cast<unsigned>(row), text);
    }
    if (frozen) m_list->Thaw();
}

int ConversationFrame::RowForMessage(int index) const {
    int row = -1;
    for (int r = 0; r < static_cast<int>(m_rows.size()); r++) {
        if (m_rows[r] <= index) row = r;
    }
    return row;
}

void ConversationFrame::AppendRow(int index) {
    if (!ShowsRow(index)) return;
    int pending = static_cast<int>(m_rows.size());
    if (pending < static_cast<int>(m_list->GetCount())) {
        m_list->Insert(RowText(index), pending);
    } else {
        m_list->Append(RowText(index));
    }
    m_rows.push_back(index);
}

void ConversationFrame::FillList(int select) {
    m_beforeCompaction = BeforeLatestCompaction(m_messages);
    m_list->Freeze();
    m_list->Clear();
    m_rows.clear();
    wxArrayString rows;
    for (int i = 0; i < static_cast<int>(m_messages.size()); i++) {
        if (!ShowsRow(i)) continue;
        rows.Add(RowText(i));
        m_rows.push_back(i);
    }
    if (!rows.empty()) m_list->Append(rows);
    m_pendingRow = false;
    if (m_running) SetPendingRow(true);
    if (QueuedShown()) {
        for (const auto& q : m_queued) m_list->Append(U("Queued: " + OneLine(q, kMaxRowChars)));
    }
    int row = RowForMessage(select);
    if (row >= 0) m_list->SetSelection(row);
    m_list->Thaw();
}

int ConversationFrame::SelectedMessage() const {
    int row = m_list->GetSelection();
    if (row < 0 || row >= static_cast<int>(m_rows.size())) return -1;
    return m_rows[row];
}

void ConversationFrame::SetPendingRow(bool force) {
    if (!m_running || !PendingShown()) return;
    std::string name = m_streamModel.empty() ? std::string("Assistant") : ModelDisplayName(m_conv.settings.providerId, m_streamModel);
    std::string text;
    if (!m_runningTool.empty()) text = m_runningTool;
    else if (!m_streamText.empty()) text = name + ": " + OneLine(m_streamText, kMaxRowChars);
    else if (!m_streamReasoning.empty()) text = name + " is thinking: " + OneLine(m_streamReasoning, 400);
    else if (StartsWith(m_statusText, "Waiting")) text = name + ": waiting for a response";
    else text = name + ": " + m_statusText;
    wxString row = U(text);
    int index = static_cast<int>(m_rows.size());
    if (!m_pendingRow) {
        m_list->Insert(row, index);  // before any queued messages
        m_pendingRow = true;
        return;
    }
    // Leave the row alone while it is selected, so a screen reader is not made
    // to read it again and again; it is brought up to date when the reply ends.
    if (!force && m_list->GetSelection() == index && m_list->HasFocus()) return;
    if (index < static_cast<int>(m_list->GetCount()) && m_list->GetString(index) != row) m_list->SetString(index, row);
}

void ConversationFrame::RemovePendingRow() {
    if (!m_pendingRow) return;
    int index = static_cast<int>(m_rows.size());
    bool wasSelected = m_list->GetSelection() == index;
    if (index < static_cast<int>(m_list->GetCount())) m_list->Delete(index);
    m_pendingRow = false;
    if (wasSelected && !m_rows.empty()) m_list->SetSelection(static_cast<int>(m_rows.size()) - 1);
}

void ConversationFrame::UpdateTitle() {
    std::string title = m_conv.title;
    if (title.empty()) {
        title = m_conv.type == ConversationType::Code       ? "Untitled code conversation"
                : m_conv.type == ConversationType::Computer ? "Untitled computer use"
                                                            : "Untitled chat";
    }
    SetTitle(U(title) + " - FastChat");
}

void ConversationFrame::SetStatus(const wxString& text) {
    m_statusText = S(text);
    SetStatusText(text, 0);
}

void ConversationFrame::UpdateStatusBar() {
    SetStatusText(U(m_statusText), 0);
    ProviderConfig provider;
    std::string model, error;
    if (!ResolveModel(provider, model, error)) {
        SetStatusText(U(error), 1);
        SetStatusText("", 2);
    } else {
        SetStatusText(U(ModelDisplayName(provider.id, model)) + " on " + U(provider.name), 1);
        ModelInfo info;
        AppProviderCache().FindModel(provider.id, model, info);
        // The context: what the last response read and wrote, and anything since.
        bool exact = false;
        int64_t used = ContextUsed(exact);
        wxString ctx = "Context " + wxString(exact ? "" : "about ") + U(FormatTokensShort(used));
        if (info.contextLength > 0) {
            ctx += " of " + U(FormatTokensShort(info.contextLength)) + " (" +
                   U(FormatPercent(static_cast<double>(used) / info.contextLength)) + ")";
        }
        SetStatusText(ctx, 2);

        // Credits, where the provider reports them
        AccountInfo account;
        bool haveAccount = AppProviderCache().GetAccount(provider.id, account);
        if (haveAccount && account.creditsRemaining >= 0) {
            SetStatusText("Credits " + U(FormatMoney(account.creditsRemaining)), 4);
        } else if (haveAccount && !account.summary.empty()) {
            SetStatusText(U(account.summary), 4);
        } else {
            SetStatusText("", 4);
        }
    }

    // Last response and totals
    double total = 0;
    bool anyCost = false;
    int64_t totalIn = 0, totalOut = 0;
    const Message* lastReply = nullptr;
    for (const auto& m : m_messages) {
        if (m.role != Role::Assistant) continue;
        totalIn += m.usage.inputTokens;
        totalOut += m.usage.outputTokens;
        if (m.usage.cost >= 0) {
            total += m.usage.cost;
            anyCost = true;
        }
        if (m.usage.HasTokens()) lastReply = &m;
    }
    wxString usage;
    if (lastReply) {
        usage = "Last " + U(FormatTokensShort(lastReply->usage.inputTokens)) + " in, " +
                U(FormatTokensShort(lastReply->usage.outputTokens)) + " out";
        if (lastReply->usage.cost >= 0) usage += ", " + U(FormatMoney(lastReply->usage.cost));
        if (anyCost) usage += "; total " + U(FormatMoney(total));
    }
    SetStatusText(usage, 3);
}

bool ConversationFrame::WindowActive() const {
    return const_cast<ConversationFrame*>(this)->IsActive();
}

EventContext ConversationFrame::MakeContext() const {
    EventContext ctx;
    ctx.windowActive = WindowActive();
    std::string title = m_conv.title.empty() ? "untitled conversation" : m_conv.title;
    ctx.Set("conversation", title);
    ProviderConfig provider;
    std::string model, error;
    if (ResolveModel(provider, model, error)) {
        ctx.Set("model", ModelDisplayName(provider.id, model));
        ctx.Set("provider", provider.name);
    }
    return ctx;
}

// ---------------------------------------------------------------------------
// Sending
// ---------------------------------------------------------------------------

bool ConversationFrame::ResolveModel(ProviderConfig& provider, std::string& model, std::string& error) const {
    const Settings& s = AppSettings();
    const ProviderConfig* p = nullptr;
    if (!m_conv.settings.providerId.empty()) {
        p = s.FindProvider(m_conv.settings.providerId);
        if (!p) {
            error = "Its provider was removed; choose a model (Ctrl+M)";
            return false;
        }
        model = m_conv.settings.model;
    } else {
        p = s.DefaultProvider();
        if (!p) {
            error = "No provider: add one in Settings (Ctrl+Comma)";
            return false;
        }
        model = s.general.defaultModel;
    }
    if (model.empty()) model = CreateProvider(*p)->DefaultModel();
    if (model.empty()) {
        error = "No model chosen: press Ctrl+M";
        return false;
    }
    provider = *p;
    return true;
}

std::string ConversationFrame::SystemPrompt() const {
    const GeneralSettings& g = AppSettings().general;
    if (m_conv.type == ConversationType::Code) {
        std::string prompt = CodeSystemPrompt(m_conv.folder);
        std::string extra = m_conv.settings.systemPrompt ? *m_conv.settings.systemPrompt : g.codeSystemPrompt;
        if (!Trim(extra).empty()) prompt += "\n\n" + extra;
        return prompt;
    }
    return m_conv.settings.systemPrompt ? *m_conv.settings.systemPrompt : g.chatSystemPrompt;
}

void ConversationFrame::Send() {
    std::string text = Trim(S(m_input->GetValue()));
    if (text.empty() && m_attachments.empty()) return;
    if (m_running) {
        // Sent while it works: it goes to the model at its next step.
        Message queued;
        queued.role = Role::User;
        queued.conversationId = m_conv.id;
        queued.content = S(m_input->GetValue());
        AttachToMessage(queued, m_attachments, AttachmentFolder());
        m_runner->Enqueue(queued);
        m_queued.push_back(queued.content + AttachmentsSuffix(queued));
        if (QueuedShown()) m_list->Append(U("Queued: " + OneLine(m_queued.back(), kMaxRowChars)));
        m_input->Clear();
        m_attachments.clear();
        UpdateAttachments();
        NotifyEvent(EventId::MessageSent, MakeContext(), &m_conv.settings);
        SetStatus("Queued: it goes to the model at its next step. Delete on it in the list takes it back.");
        return;
    }
    ProviderConfig provider;
    std::string model, error;
    if (!ResolveModel(provider, model, error)) {
        ShowError(this, U(error));
        return;
    }
    Message m;
    m.role = Role::User;
    m.conversationId = m_conv.id;
    m.content = S(m_input->GetValue());
    AttachToMessage(m, m_attachments, AttachmentFolder());
    if (!AppDatabase().AddMessage(m)) {
        ShowError(this, "The message could not be saved: " + U(AppDatabase().LastError()));
        return;
    }
    m_messages.push_back(m);
    AppendRow(static_cast<int>(m_messages.size()) - 1);
    m_input->Clear();
    m_attachments.clear();
    UpdateAttachments();
    NotifyEvent(EventId::MessageSent, MakeContext(), &m_conv.settings);
    StartTurn();
    m_main->ConversationChanged(m_conv.id);
}

void ConversationFrame::ChooseAttachments() {
    wxFileDialog dlg(this, "Attach files", "", "",
                     "All files|*.*|Images, PDFs and text files|*.png;*.jpg;*.jpeg;*.gif;*.webp;*.pdf;*.txt;*.md;*.csv;*.json;*.xml;*.log;"
                     "*.py;*.c;*.cpp;*.h;*.js;*.ts;*.html;*.css",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST | wxFD_MULTIPLE);
    if (dlg.ShowModal() != wxID_OK) return;
    wxArrayString paths;
    dlg.GetPaths(paths);
    AttachPaths(paths);
    m_input->SetFocus();
}

std::string ConversationFrame::AttachmentFolder() const {
    return m_conv.type == ConversationType::Code ? m_conv.folder : std::string();
}

void ConversationFrame::AttachPaths(const wxArrayString& paths) {
    wxString problems;
    for (const auto& path : paths) {
        Attachment a;
        std::string error;
        if (LoadAttachment(S(path), a, error)) {
            // A file that is not an image, PDF or text goes whole only to a code
            // conversation (saved in its folder).
            error = AttachmentProblem(a, !AttachmentFolder().empty());
            if (error.empty()) {
                AddAttachment(a);
                continue;
            }
        }
        problems += (problems.empty() ? "" : "\n") + U(error);
    }
    if (!problems.empty()) ShowError(this, problems, "Attach files");
}

void ConversationFrame::AddAttachment(const Attachment& a) {
    m_attachments.push_back(a);
    UpdateAttachments();
    std::string said = "Attached " + a.name;
    if (m_attachments.size() > 1) said += ", " + std::to_string(m_attachments.size()) + " attachments";
    AppSpeech().Announce(said);
    SetStatus(U(said));
}

// The clipboard's image, or files copied in a file manager.
bool ConversationFrame::PasteAttachments() {
    wxClipboardLocker lock;
    if (!lock) return false;
    if (wxTheClipboard->IsSupported(wxDF_FILENAME)) {
        wxFileDataObject files;
        if (wxTheClipboard->GetData(files) && !files.GetFilenames().empty()) {
            AttachPaths(files.GetFilenames());
            return true;
        }
    }
    if (!wxTheClipboard->IsSupported(wxDF_BITMAP)) return false;
    wxBitmapDataObject bitmap;
    if (!wxTheClipboard->GetData(bitmap) || !bitmap.GetBitmap().IsOk()) return false;
    if (!wxImage::FindHandler(wxBITMAP_TYPE_PNG)) wxImage::AddHandler(new wxPNGHandler);
    wxImage image = bitmap.GetBitmap().ConvertToImage();
    // As a PNG, made smaller until it is within what the services take.
    std::string data;
    for (int tries = 0; tries < 6; tries++) {
        wxMemoryOutputStream out;
        if (!image.SaveFile(out, wxBITMAP_TYPE_PNG)) break;
        data.resize(out.GetSize());
        out.CopyTo(data.data(), data.size());
        if (data.size() <= kMaxImageBytes) break;
        image.Rescale(image.GetWidth() * 3 / 4, image.GetHeight() * 3 / 4, wxIMAGE_QUALITY_HIGH);
    }
    Attachment a;
    std::string error;
    if (data.empty() || !MakeAttachment("Pasted image " + std::to_string(++m_pasted) + ".png", data, a, error)) {
        ShowError(this, error.empty() ? wxString("The pasted image could not be attached.") : U(error), "Paste");
        return true;
    }
    AddAttachment(a);
    return true;
}

void ConversationFrame::RemoveAttachment(int index) {
    if (index < 0 || index >= static_cast<int>(m_attachments.size())) return;
    std::string name = m_attachments[index].name;
    m_attachments.erase(m_attachments.begin() + index);
    UpdateAttachments();
    if (!m_attachments.empty()) m_attachList->SetSelection(std::min(index, static_cast<int>(m_attachments.size()) - 1));
    else m_input->SetFocus();
    AppSpeech().Announce("Removed " + name);
}

void ConversationFrame::UpdateAttachments() {
    m_attachList->Clear();
    for (const auto& a : m_attachments) m_attachList->Append(U(DescribeAttachment(a)));
    bool any = !m_attachments.empty();
    m_attachLabel->SetLabel(any ? wxString::Format("Attachme&nts (%d, Delete removes one)", static_cast<int>(m_attachments.size()))
                                : wxString("Attachme&nts"));
    if (any && m_attachList->GetSelection() < 0) m_attachList->SetSelection(0);
    m_attachLabel->Show(any);
    m_attachList->Show(any);
    m_panel->Layout();
}

void ConversationFrame::Compact() {
    if (m_running) {
        SetStatus("Wait for the response to finish, or stop it, before compacting");
        return;
    }
    ProviderConfig provider;
    std::string model, error;
    if (!ResolveModel(provider, model, error)) {
        ShowError(this, U(error));
        return;
    }
    const ProviderKindInfo* kind = FindProviderKind(provider.kind);
    if (kind && kind->style == ApiStyle::ClaudeCode) {
        // Claude Code compacts its own session.
        m_input->SetValue("/compact");
        Send();
        return;
    }
    if (kind && (kind->style == ApiStyle::Codex || kind->style == ApiStyle::Freebuff)) {
        ShowError(this, U(std::string(kind->displayName) + " compacts its context on its own; FastChat cannot ask it to."));
        return;
    }
    if (ContextMessages(m_messages).size() < 3) {
        SetStatus("There is not enough to compact yet");
        return;
    }
    StartTurn(true);
}

bool ConversationFrame::StartTurn(bool compactOnly) {
    if (m_running) return false;
    ProviderConfig provider;
    std::string model, error;
    if (!ResolveModel(provider, model, error)) {
        ShowError(this, U(error));
        return false;
    }
    const GeneralSettings& g = AppSettings().general;
    ChatTurn turn;
    turn.provider = provider;
    turn.request.model = model;
    turn.request.systemPrompt = SystemPrompt();
    bool agent = false;
    if (const ProviderKindInfo* kind = FindProviderKind(provider.kind);
        kind && (kind->style == ApiStyle::ClaudeCode || kind->style == ApiStyle::Codex ||
                 kind->style == ApiStyle::Freebuff)) {
        // Coding agents have their own instructions; add only the user's.
        agent = true;
        const GeneralSettings& gs = AppSettings().general;
        if (m_conv.settings.systemPrompt) turn.request.systemPrompt = *m_conv.settings.systemPrompt;
        else turn.request.systemPrompt = m_conv.type == ConversationType::Code ? gs.codeSystemPrompt : gs.chatSystemPrompt;
    }
    turn.request.messages = ContextMessages(m_messages, agent);
    turn.request.temperature = m_conv.settings.temperature;
    turn.request.maxTokens = m_conv.settings.maxTokens.value_or(g.maxTokens);
    turn.request.reasoningEffort = m_conv.settings.reasoningEffort.empty() ? g.reasoningEffort : m_conv.settings.reasoningEffort;
    turn.tools = m_conv.type == ConversationType::Code;
    turn.webTools = m_conv.type != ConversationType::Computer && m_conv.settings.webTools.value_or(g.webTools);
    turn.maxSteps = g.maxToolSteps;
    turn.toolContext.root = m_conv.folder;
    turn.codexWritableFolders = m_conv.settings.codexWritableFolders;
    turn.codexSourceThread = m_conv.settings.codexSourceThread;
    turn.toolContext.commandApproval = m_conv.settings.commandApproval.empty() ? g.commandApproval : m_conv.settings.commandApproval;
    turn.agentMode = provider.kind == "claude_code" ? m_conv.settings.agentMode : std::string();
    if (m_conv.type == ConversationType::Computer) {
        const ProviderKindInfo* kind = FindProviderKind(provider.kind);
        if (kind && (kind->style == ApiStyle::ClaudeCode || kind->style == ApiStyle::Codex ||
                     kind->style == ApiStyle::Freebuff)) {
            ShowError(this, "Computer use needs a model from an API provider (Anthropic, OpenAI, Gemini, OpenRouter...), "
                            "not a coding agent. Choose another model with Ctrl+M.");
            return false;
        }
        turn.computer = true;
        // Screenshots go to models that can see them; the others work from the accessibility tree.
        ModelInfo info;
        AppProviderCache().FindModel(provider.id, model, info);
        turn.vision = info.vision || provider.kind == "openai" || provider.kind == "anthropic" ||
                      provider.kind == "gemini" || provider.kind == "xai";
        // The engine adds the computer use instructions; this is only the user's own.
        turn.request.systemPrompt = m_conv.settings.systemPrompt.value_or(std::string());
        turn.toolContext.commandApproval =
            m_conv.settings.commandApproval.empty() ? g.computerApproval : m_conv.settings.commandApproval;
    }
    if (m_autoApprove) turn.toolContext.commandApproval = "auto";

    // Compaction: asked for, or automatic when the context is filling up.
    // Coding agents manage their own context.
    int64_t lastId = 0, beforeNew = 0;
    for (int i = static_cast<int>(m_messages.size()) - 1; i >= 0; i--) {
        if (!lastId) lastId = m_messages[i].id;
        if (m_messages[i].role != Role::User || GetNoteKind(m_messages[i]) != NoteKind::None) {
            beforeNew = m_messages[i].id;
            break;
        }
    }
    if (compactOnly) {
        turn.compactOnly = true;
        turn.compactThrough = lastId;
        m_compacting = true;
    } else if (!agent && g.autoCompactPercent > 0 && beforeNew) {
        ModelInfo info;
        AppProviderCache().FindModel(provider.id, model, info);
        bool exact = false;
        if (info.contextLength > 0 && ContextUsed(exact) * 100 >= info.contextLength * g.autoCompactPercent) {
            turn.compactFirst = true;
            turn.compactThrough = beforeNew;
        }
    }
    turn.toolContext.commandTimeoutMs = static_cast<unsigned>(g.commandTimeoutSec) * 1000;

    m_running = true;
    m_gotText = m_gotReasoning = false;
    m_streamText.clear();
    m_streamReasoning.clear();
    m_speechBuffer.clear();
    m_reasoningSpeechBuffer.clear();
    m_spokeFirstSentence = false;
    m_streamModel = model;
    m_turnStartMs = NowMillis();
    SetStatus(compactOnly ? wxString("Compacting the conversation")
                          : "Waiting for " + U(ModelDisplayName(provider.id, model)));
    SetPendingRow(true);
    m_timer.Start(700);
    m_send->SetLabel("&Send");
    bool computer = turn.computer;
    if (!m_runner->Start(std::move(turn))) {
        m_running = false;
        m_timer.Stop();
        RemovePendingRow();
        return false;
    }
    if (computer) {
        // Focus will be in other windows, out of Escape's reach: a key that works anywhere.
#ifdef __WXOSX__
        // Control, not Command: Command+Option+Escape is the system's Force Quit.
        m_stopHotkey = RegisterHotKey(kStopHotkeyId, wxMOD_RAW_CONTROL | wxMOD_ALT, WXK_ESCAPE);
        const char* stopKeys = "Control+Option+Escape";
#elif defined(__WXGTK__)
        // GTK has no global hotkeys in wxWidgets: the desktop layer grabs the key from X.
        wxWeakRef<ConversationFrame> self(this);
        m_stopHotkey = GrabStopKey([self]() {
            PostToUi([self]() {
                if (self) self->Stop();
            });
        });
        const char* stopKeys = "Ctrl+Alt+Escape";
#else
        m_stopHotkey = RegisterHotKey(kStopHotkeyId, wxMOD_CONTROL | wxMOD_ALT, WXK_ESCAPE);
        const char* stopKeys = "Ctrl+Alt+Escape";
#endif
        SetStatus(m_stopHotkey ? wxString("Working on your computer. ") + stopKeys + " stops it from any window."
                               : wxString("Working on your computer. Escape here stops it."));
    }
    return true;
}

void ConversationFrame::ReleaseStopHotkey() {
    if (m_stopHotkey) {
#ifdef __WXGTK__
        ReleaseStopKey();
#else
        UnregisterHotKey(kStopHotkeyId);
#endif
        m_stopHotkey = false;
    }
}

// ---------------------------------------------------------------------------
// Streaming speech
// ---------------------------------------------------------------------------

void ConversationFrame::StreamSpeech(const std::string& text, bool reasoning) {
    EffectiveSpeech s = ResolveSpeech(&m_conv.settings);
    if (!s.enabled || s.speakResponses != SpeakResponses::WhileStreaming) return;
    if (reasoning && !s.speakReasoning) return;
    std::string& buffer = reasoning ? m_reasoningSpeechBuffer : m_speechBuffer;
    buffer += text;
    // Up to the last sentence end (". ", "! ", "? ", ": " or a line break).
    size_t cut = std::string::npos;
    for (size_t i = 0; i + 1 < buffer.size(); i++) {
        char c = buffer[i];
        char next = buffer[i + 1];
        if (c == '\n' || ((c == '.' || c == '!' || c == '?' || c == ':') && (next == ' ' || next == '\n'))) cut = i + 1;
    }
    if (cut == std::string::npos) return;
    std::string sentence = buffer.substr(0, cut);
    buffer.erase(0, cut);
    // Inside an unfinished code block, wait for its end so it can be handled whole.
    size_t fences = 0;
    for (size_t p = sentence.find("```"); p != std::string::npos; p = sentence.find("```", p + 3)) fences++;
    if (fences % 2 == 1) {
        buffer = sentence + buffer;
        return;
    }
    if (!WindowActive() && !s.speakInBackground) return;
    std::string spoken = PrepareForSpeech(sentence);
    if (Trim(spoken).empty()) return;
    bool interrupt = !m_spokeFirstSentence && s.interrupt;
    m_spokeFirstSentence = true;
    AppSpeech().Speak(spoken, interrupt, s.voice, s.rate);
}

void ConversationFrame::FlushStreamSpeech(bool reasoning) {
    std::string& buffer = reasoning ? m_reasoningSpeechBuffer : m_speechBuffer;
    if (Trim(buffer).empty()) {
        buffer.clear();
        return;
    }
    // Two line breaks: the scan for sentence ends looks one character ahead.
    std::string rest = buffer + "\n\n";
    buffer.clear();
    StreamSpeech(rest, reasoning);
    buffer.clear();
}

// ---------------------------------------------------------------------------
// ChatListener
// ---------------------------------------------------------------------------

void ConversationFrame::OnReasoningDelta(const std::string& text) {
    if (!m_gotReasoning) {
        m_gotReasoning = true;
        SetStatus("Thinking");
        NotifyEvent(EventId::ReasoningStarted, MakeContext(), &m_conv.settings);
    }
    m_streamReasoning += text;
    StreamSpeech(text, true);
}

void ConversationFrame::OnTextDelta(const std::string& text) {
    if (!m_gotText) {
        m_gotText = true;
        FlushStreamSpeech(true);
        SetStatus("Responding");
        NotifyEvent(EventId::ResponseStarted, MakeContext(), &m_conv.settings);
        SetPendingRow(true);
    }
    m_streamText += text;
    StreamSpeech(text, false);
}

void ConversationFrame::OnToolCallStarted(const std::string& toolName) {
    SetStatus("Preparing " + U(toolName));
}

void ConversationFrame::OnMessage(Message& message) {
    message.conversationId = m_conv.id;
    AppDatabase().AddMessage(message);
    bool followLast = m_list->GetSelection() >= static_cast<int>(m_rows.size()) - 1;
    if (message.role == Role::Tool) m_runningTool.clear();
    RemovePendingRow();
    m_messages.push_back(message);
    size_t rowsBefore = m_rows.size();
    AppendRow(static_cast<int>(m_messages.size()) - 1);
    if (followLast && m_list->HasFocus() && m_rows.size() > rowsBefore) {
        m_list->SetSelection(static_cast<int>(m_rows.size()) - 1);
    }

    if (message.role == Role::Assistant) {
        EffectiveSpeech s = ResolveSpeech(&m_conv.settings);
        if (s.speakResponses == SpeakResponses::WhileStreaming) {
            FlushStreamSpeech(true);
            FlushStreamSpeech(false);
        } else if (s.speakResponses == SpeakResponses::WhenComplete) {
            bool interrupt = s.interrupt;
            if (s.speakReasoning && !message.reasoning.empty()) {
                SpeakResponseText(message.reasoning, &m_conv.settings, WindowActive(), interrupt);
                interrupt = false;
            }
            if (!message.content.empty()) SpeakResponseText(message.content, &m_conv.settings, WindowActive(), interrupt);
        }
        // The next step of a tool loop streams afresh.
        m_streamText.clear();
        m_streamReasoning.clear();
        m_gotText = m_gotReasoning = false;
        m_spokeFirstSentence = false;
    } else if (message.role == Role::Tool) {
        EventContext ctx = MakeContext();
        ctx.Set("tool", message.toolName).Set("summary", message.reasoning);
        int index = static_cast<int>(m_messages.size()) - 1;
        ctx.soundVariants = ToolSoundVariants(message.toolName, IsCommandToolName(message.toolName) ? CommandOf(index) : std::string());
        NotifyEvent(message.toolError ? EventId::ToolFailed : EventId::ToolResult, ctx, &m_conv.settings);
    } else if (GetNoteKind(message) == NoteKind::Compaction || IsAgentCompactionNote(message)) {
        // The list now starts at the summary, as the model's context does.
        FillList(static_cast<int>(m_messages.size()) - 1);
        NotifyEvent(EventId::Compacted, MakeContext(), &m_conv.settings);
        SetStatus(GetNoteKind(message) == NoteKind::Compaction ? wxString("Compacted") : U(message.content));
    }
    if (m_running) SetPendingRow(true);
    UpdateStatusBar();
}

void ConversationFrame::OnQueuedDelivered(Message& message) {
    // The first queued row becomes a real message.
    if (!m_queued.empty()) {
        int row = QueuedStart();
        if (QueuedShown() && row < static_cast<int>(m_list->GetCount())) m_list->Delete(row);
        m_queued.erase(m_queued.begin());
    }
    OnMessage(message);
}

void ConversationFrame::OnActivity(const ActivityEvent& e) {
    // Find it by id, or by the tool call that started it.
    Activity* a = nullptr;
    for (auto& existing : m_activities) {
        if ((!e.id.empty() && existing.info.id == e.id) ||
            (e.id.empty() && !e.toolUseId.empty() && existing.info.toolUseId == e.toolUseId)) {
            a = &existing;
            break;
        }
    }
    bool isNew = !a;
    if (isNew) {
        m_activities.emplace_back();
        a = &m_activities.back();
        a->startedMs = NowMillis();
    }
    bool wasRunning = a->Running();
    ActivityEvent& i = a->info;
    auto take = [](std::string& field, const std::string& value) {
        if (!value.empty()) field = value;
    };
    take(i.id, e.id);
    take(i.toolUseId, e.toolUseId);
    take(i.kind, e.kind);
    take(i.description, e.description);
    take(i.status, e.status);
    take(i.agentType, e.agentType);
    take(i.prompt, e.prompt);
    take(i.progress, e.progress);
    take(i.lastTool, e.lastTool);
    take(i.outputFile, e.outputFile);
    take(i.summary, e.summary);
    if (e.tokens >= 0) i.tokens = e.tokens;
    if (e.toolUses >= 0) i.toolUses = e.toolUses;
    if (e.durationMs >= 0) i.durationMs = e.durationMs;
    if (e.background) i.background = true;
    if (!e.line.empty()) a->lines.push_back(e.line);

    // Agents and shells are worth hearing about; single tool runs are not.
    bool notable = i.kind == "agent" || (i.kind == "shell" && i.background);
    if (isNew && notable && a->Running()) {
        EventContext ctx = MakeContext();
        ctx.Set("tool", ActivityTitle(*a));
        ctx.soundVariants = {i.kind};
        NotifyEvent(EventId::TaskStarted, ctx, &m_conv.settings);
    }
    if (wasRunning && !a->Running()) {
        a->endedMs = NowMillis();
        if (notable) {
            EventContext ctx = MakeContext();
            ctx.Set("tool", ActivityTitle(*a)).Set("summary", i.status);
            ctx.soundVariants = {i.kind + "-" + i.status, i.kind};  // "agent-failed", then "agent"
            NotifyEvent(EventId::TaskFinished, ctx, &m_conv.settings);
        }
    }
    // The waiting row shows a working subagent's current step.
    if (i.kind == "agent" && a->Running() && !i.progress.empty()) {
        m_runningTool = ActivityTitle(*a) + ": " + i.progress;
        SetPendingRow(true);
    }
    if (m_activityWindow) m_activityWindow->Update(false);
}

void ConversationFrame::ShowActivity() {
    if (m_activityWindow) {
        m_activityWindow->Raise();
        m_activityWindow->Show();
        return;
    }
    std::string title = m_conv.title.empty() ? std::string("untitled") : m_conv.title;
    m_activityWindow = new ActivityWindow(this, U(title), [this]() -> const std::vector<Activity>& { return m_activities; });
    m_activityWindow->Show();
}

void ConversationFrame::OnStatus(const std::string& text) {
    SetStatus(U(text));
    SetPendingRow(true);
}

void ConversationFrame::OnProblem(const std::string& error, const std::string& details) {
    // Saved in the conversation, so the details can be read later (Enter on it).
    Message note = MakeNote(NoteKind::Error, error, {{"details", details}});
    note.createdAt = NowSeconds();
    OnMessage(note);
}

bool ConversationFrame::TakeBackQueued(int row) {
    if (!QueuedShown()) return false;
    int first = QueuedStart();
    int q = row - first;
    if (row < 0 || q < 0 || q >= static_cast<int>(m_queued.size())) return false;
    if (!m_runner->CancelQueued(static_cast<size_t>(q))) {
        SetStatus("That message has already gone to the model");
        return true;
    }
    m_queued.erase(m_queued.begin() + q);
    m_list->Delete(row);
    if (row < static_cast<int>(m_list->GetCount())) m_list->SetSelection(row);
    else if (row > 0) m_list->SetSelection(row - 1);
    SetStatus("Took the queued message back");
    return true;
}

int64_t ConversationFrame::ContextUsed(bool& exact) const {
    // What the next request carries: the last response's own count when it is
    // newer than any compaction, otherwise an estimate of what would be sent.
    int lastUsage = -1, lastCompaction = -1;
    for (int i = static_cast<int>(m_messages.size()) - 1; i >= 0; i--) {
        if (lastUsage < 0 && m_messages[i].role == Role::Assistant && m_messages[i].usage.HasTokens()) lastUsage = i;
        if (lastCompaction < 0 && GetNoteKind(m_messages[i]) == NoteKind::Compaction) lastCompaction = i;
    }
    if (lastUsage > lastCompaction) {
        exact = true;
        int64_t used = m_messages[lastUsage].usage.inputTokens + m_messages[lastUsage].usage.outputTokens;
        for (size_t i = lastUsage + 1; i < m_messages.size(); i++) {
            if (GetNoteKind(m_messages[i]) == NoteKind::None) used += EstimateTokens(m_messages[i].content);
        }
        return used;
    }
    exact = false;
    int64_t used = EstimateTokens(SystemPrompt());
    for (const auto& m : ContextMessages(m_messages)) used += EstimateTokens(m.content) + EstimateTokens(m.reasoning) / 2;
    return used;
}

void ConversationFrame::OnToolRunning(const ToolCall& call, const std::string& description) {
    SetStatus(U(description));
    std::string command;
    if (IsCommandToolName(call.name)) {
        json args = ArgumentsToObject(call.arguments);
        command = args.contains("command") && args["command"].is_string() ? args["command"].get<std::string>() : std::string();
        m_runningTool = "Running command: " + OneLine(command.empty() ? description : command);
    } else {
        m_runningTool = "Running: " + description;
    }
    EventContext ctx = MakeContext();
    ctx.Set("tool", description).Set("summary", description);
    ctx.soundVariants = ToolSoundVariants(call.name, command);
    NotifyEvent(EventId::ToolCall, ctx, &m_conv.settings);
    SetPendingRow(true);
}

void ConversationFrame::OnApproveCommand(const std::string& what, bool isCommand, std::function<void(bool)> answer) {
    // The setting as it is now, which may have changed since the turn began
    // (unless Claude Code's own mode decides what is asked).
    bool agentDecides = UsesClaudeCode() && !m_conv.settings.agentMode.empty();
    std::string approval = EffectiveApproval();
    if (m_autoApprove || (!agentDecides && approval == "auto")) {
        answer(true);
        return;
    }
    if (!agentDecides && approval == "deny") {
        answer(false);
        return;
    }
    EventContext ctx = MakeContext();
    ctx.Set("summary", what).Set("tool", what);
    NotifyEvent(EventId::ApprovalNeeded, ctx, &m_conv.settings);
    if (IsIconized()) Iconize(false);
    Raise();
    // Commands, and a coding agent's other actions (writing or editing files...).
    ApprovalRequest request;
    if (isCommand) {
        request.title = "Run command";
        request.question = m_conv.folder.empty() ? wxString("Run this command?") : "Run this command in " + U(m_conv.folder) + "?";
        request.boxLabel = "&Command:";
        request.yesLabel = "&Run";
        request.noLabel = "&Don't run";
    } else {
        request.title = "Allow action";
        request.question = "Allow this?";
        request.boxLabel = "&Details:";
        request.yesLabel = "&Allow";
        request.noLabel = "&Don't allow";
    }
    request.what = what;
    bool all = false;
    bool yes = AskToAllow(this, request, all);
    if (all) m_autoApprove = true;
    if (isCommand) SetStatus(yes ? "Running " + U(OneLine(what, 80)) : wxString("Command declined"));
    else SetStatus(yes ? "Allowed" : "Declined");
    answer(yes);
}

void ConversationFrame::OnApprovePermission(const std::string& what, bool sessionOption,
                                            std::function<void(PermissionDecision)> answer) {
    if (EffectiveApproval() == "deny") {
        answer(PermissionDecision::Deny);
        return;
    }
    EventContext ctx = MakeContext();
    ctx.Set("summary", what).Set("tool", what);
    NotifyEvent(EventId::ApprovalNeeded, ctx, &m_conv.settings);
    if (IsIconized()) Iconize(false);
    Raise();
    ApprovalRequest request{"Codex approval", "Allow Codex to proceed?", "&Details:", what,
                            sessionOption ? "&Allow access" : "&Allow once", "&Deny",
                            sessionOption ? "Keep this access for the Codex &session" : ""};
    bool session = false;
    bool allowed = AskToAllow(this, request, session);
    SetStatus(allowed ? "Allowed" : "Declined");
    answer(!allowed ? PermissionDecision::Deny : session ? PermissionDecision::AllowSession
                                                          : PermissionDecision::AllowOnce);
}

void ConversationFrame::OnAskQuestions(const std::vector<AgentQuestion>& questions,
                                       std::function<void(bool, std::vector<std::string>)> answer) {
    // Always asked, even with everything allowed: it is a question, not a permission.
    EventContext ctx = MakeContext();
    ctx.Set("summary", questions.empty() ? std::string() : questions.front().question).Set("tool", "question");
    NotifyEvent(EventId::QuestionAsked, ctx, &m_conv.settings);
    if (IsIconized()) Iconize(false);
    Raise();
    ProviderConfig provider;
    std::string model, error;
    wxString asker = ResolveModel(provider, model, error) && !provider.name.empty() ? U(provider.name) : wxString("The model");
    std::vector<std::string> answers;
    bool answered = AskAgentQuestions(this, asker, questions, answers);
    SetStatus(answered ? wxString("Answered") : wxString("Not answered"));
    answer(answered, answers);
}

void ConversationFrame::OnApprovePlan(const std::string& plan, std::function<void(PlanDecision)> answer) {
    // Always asked: it is a decision about the work, not a permission.
    EventContext ctx = MakeContext();
    ctx.Set("summary", "Plan ready").Set("tool", "plan");
    NotifyEvent(EventId::QuestionAsked, ctx, &m_conv.settings);
    if (IsIconized()) Iconize(false);
    Raise();
    ProviderConfig provider;
    std::string model, error;
    wxString asker = ResolveModel(provider, model, error) && !provider.name.empty() ? U(provider.name) : wxString("The model");
    PlanDecision decision = AskPlanApproval(this, asker, plan, provider.kind == "codex");
    SetStatus(decision.start ? "Starting on the plan" : "Keeping on planning");
    answer(decision);
}

void ConversationFrame::OnAgentModeChanged(const std::string& mode) {
    ProviderConfig provider;
    std::string model, error;
    if (ResolveModel(provider, model, error) && provider.kind == "codex") {
        SetPermission(mode);
        return;
    }
    if (mode == m_conv.settings.agentMode) return;
    m_conv.settings.agentMode = mode;
    SaveConversation();
    wxString said = "Mode: " + PermissionName(mode);
    SetStatus(said);
    AppSpeech().Announce(S(said));
}

void ConversationFrame::OnFinished(Outcome outcome, const std::string& error) {
    m_running = false;
    bool compacting = m_compacting;
    m_compacting = false;
    // Messages queued too late for this turn.
    std::vector<Message> leftover = m_runner->TakeQueued();
    if (!m_queued.empty()) {
        int first = QueuedStart();
        if (QueuedShown()) {
            for (size_t i = 0; i < m_queued.size() && first < static_cast<int>(m_list->GetCount()); i++) m_list->Delete(first);
        }
        m_queued.clear();
    }
    ReleaseStopHotkey();
    m_runningTool.clear();
    m_timer.Stop();
    RemovePendingRow();
    int64_t ms = NowMillis() - m_turnStartMs;
    char seconds[32];
    std::snprintf(seconds, sizeof(seconds), "%.1f seconds", ms / 1000.0);
    EventContext ctx = MakeContext();
    ctx.Set("duration", seconds);
    // The last reply's numbers
    for (auto it = m_messages.rbegin(); it != m_messages.rend(); ++it) {
        if (it->role == Role::Assistant) {
            ctx.Set("tokens", FormatThousands(it->usage.outputTokens));
            if (it->usage.cost >= 0) ctx.Set("cost", FormatMoney(it->usage.cost));
            break;
        }
    }
    if (compacting && outcome == Outcome::Done) {
        UpdateStatusBar();
        m_main->ConversationChanged(m_conv.id);
        HandleLeftover(outcome, leftover);
        return;
    }
    switch (outcome) {
        case Outcome::Done:
            if (!error.empty()) {
                SetStatus(U(error));
                ctx.Set("error", error);
                NotifyEvent(EventId::ResponseError, ctx, &m_conv.settings);
            } else {
                SetStatus(wxString("Done in ") + seconds);
                NotifyEvent(EventId::ResponseComplete, ctx, &m_conv.settings);
            }
            break;
        case Outcome::Stopped:
            SetStatus("Stopped");
            NotifyEvent(EventId::GenerationStopped, ctx, &m_conv.settings);
            break;
        case Outcome::Failed:
            SetStatus("Error: " + U(error));
            ctx.Set("error", error);
            NotifyEvent(EventId::ResponseError, ctx, &m_conv.settings);
            break;
    }
    if (AppSettings().general.focusResponse && outcome == Outcome::Done && !m_messages.empty()) {
        if (!m_rows.empty()) m_list->SetSelection(static_cast<int>(m_rows.size()) - 1);
        m_list->SetFocus();
    }
    UpdateStatusBar();
    m_main->ConversationChanged(m_conv.id);
    if (outcome == Outcome::Done) {
        MaybeGenerateTitle();
        RefreshCredits();
    }
    HandleLeftover(outcome, leftover);
}

void ConversationFrame::HandleLeftover(Outcome outcome, std::vector<Message>& leftover) {
    if (!leftover.empty()) {
        if (outcome == Outcome::Done) {
            // Send them now, as the next turn.
            for (auto& m : leftover) {
                m.conversationId = m_conv.id;
                AppDatabase().AddMessage(m);
                m_messages.push_back(m);
                AppendRow(static_cast<int>(m_messages.size()) - 1);
            }
            StartTurn();
        } else {
            // Stopped or failed: give them back to edit or send again.
            std::string text;
            for (const auto& m : leftover) text += (text.empty() ? "" : "\n\n") + m.content;
            m_input->SetValue(U(text));
            m_input->SetInsertionPointEnd();
            SetStatus("Your queued message is back in the message box");
        }
    }
}

void ConversationFrame::MaybeGenerateTitle() {
    if (!m_conv.title.empty() || !AppSettings().general.autoTitle) return;
    std::string userText, assistantText;
    for (const auto& m : m_messages) {
        if (m.role == Role::User && userText.empty()) userText = m.content;
        if (m.role == Role::Assistant && !m.content.empty() && assistantText.empty()) assistantText = m.content;
    }
    if (userText.empty()) return;
    ProviderConfig provider;
    std::string model, error;
    const GeneralSettings& g = AppSettings().general;
    if (!g.titleProviderId.empty() && AppSettings().FindProvider(g.titleProviderId) && !g.titleModel.empty()) {
        provider = *AppSettings().FindProvider(g.titleProviderId);
        model = g.titleModel;
    } else if (!ResolveModel(provider, model, error)) {
        return;
    }
    if (m_conv.type == ConversationType::Code && !m_conv.folder.empty()) {
        userText = "(Working in " + m_conv.folder + ") " + userText;
    }
    struct Result {
        std::string title, error;
    };
    int64_t id = m_conv.id;
    RunInBackground<Result>(
        this,
        [provider, model, userText, assistantText]() {
            Result r;
            r.title = GenerateTitle(provider, model, userText, assistantText, r.error);
            return r;
        },
        [this, id](Result r) {
            if (r.title.empty() || !m_conv.title.empty() || id != m_conv.id) return;
            Conversation fresh;
            if (AppDatabase().GetConversation(id, fresh)) {
                fresh.title = r.title;
                AppDatabase().UpdateConversation(fresh);
            }
            m_conv.title = r.title;
            UpdateTitle();
            m_main->ConversationChanged(id);
            NotifyEvent(EventId::TitleGenerated, MakeContext(), &m_conv.settings);
        });
}

void ConversationFrame::RefreshCredits() {
    ProviderConfig provider;
    std::string model, error;
    if (!ResolveModel(provider, model, error)) return;
    if (provider.kind != "openrouter" && provider.kind != "deepseek" && provider.kind != "codex") return;
    if (NowSeconds() - m_lastCreditsCheck < 30) return;
    m_lastCreditsCheck = NowSeconds();
    RunInBackground<AccountInfo>(
        this,
        [provider]() {
            auto p = CreateProvider(provider);
            AccountInfo info = p->GetAccountInfo(nullptr);
            AppProviderCache().SetAccount(provider.id, info);
            return info;
        },
        [this](AccountInfo) {
            UpdateStatusBar();
            if (MainFrame* main = GetMainFrame()) main->UpdateStatus();
        });
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void ConversationFrame::OnCommand(wxCommandEvent& e) {
    int index = SelectedMessage();
    switch (e.GetId()) {
        case ID_STOP: Stop(); break;
        case ID_CHANGE_MODEL: ChangeModel(); break;
        case ID_CHAT_SETTINGS: EditSettings(); break;
        case ID_GLOBAL_SETTINGS:
            if (ShowSettingsDialog(this)) SettingsChanged();
            break;
        case ID_REGENERATE: Regenerate(); break;
        case ID_SPEAK_LAST: SpeakLastResponse(); break;
        case ID_STOP_SPEECH: AppSpeech().Stop(); break;
        case ID_COPY_LAST: CopyLastResponse(); break;
        case ID_RENAME: Rename(); break;
        case ID_INFO: ShowInfo(); break;
        case ID_EXPORT: Export(); break;
        case ID_CLEAR: ClearMessages(); break;
        case ID_COMPACT: Compact(); break;
        case ID_ACTIVITY: ShowActivity(); break;
        case ID_OPEN_FOLDER:
            if (!m_conv.folder.empty()) OpenWithSystem(m_conv.folder);
            break;
        case ID_ACCOUNT: {
            ProviderConfig provider;
            std::string model, error;
            if (ResolveModel(provider, model, error)) {
                ShowAccountInfo(this, provider);
                UpdateStatusBar();
            }
            break;
        }
        case ID_CLOSE: Close(); break;
        case ID_ATTACH: ChooseAttachments(); break;
        case ID_ACTIONS: ShowActions(); break;
        // The Mac menu bar's (MakeMacMenuBar). Copy reaches here only when the
        // focus is not in a text, which copies by itself: copy the selected message.
        case wxID_COPY:
            if (wxWindow::FindFocus() == m_list && index >= 0) CopyMessage(index);
            else e.Skip();
            break;
        case wxID_PREFERENCES:
            if (ShowSettingsDialog(this)) SettingsChanged();
            break;
        case wxID_ABOUT:
        case wxID_EXIT:
            // The main window's, as when its menu bar was the one shown.
            if (m_main) wxPostEvent(m_main, wxCommandEvent(wxEVT_MENU, e.GetId()));
            break;
        case ID_NEXT_EFFORT: NextEffort(); break;
        case ID_NEXT_MODE: NextPermission(); break;
        case ID_FOCUS_LIST:
            if (m_list->HasFocus()) m_input->SetFocus();
            else m_list->SetFocus();
            break;
        case ID_MSG_VIEW: if (index >= 0) ViewMessage(index); break;
        case ID_MSG_COPY: if (index >= 0) CopyMessage(index); break;
        case ID_MSG_COPY_CODE: if (index >= 0) CopyCodeBlocks(index); break;
        case ID_MSG_SPEAK: if (index >= 0) SpeakMessage(index); break;
        case ID_MSG_THINKING: if (index >= 0) ViewThinking(index); break;
        case ID_MSG_DETAILS: if (index >= 0) MessageDetails(index); break;
        case ID_MSG_EDIT: if (index >= 0) EditMessage(index); break;
        case ID_MSG_REGENERATE: if (index >= 0) RegenerateFrom(index); break;
        case ID_MSG_DELETE: if (index >= 0) DeleteMessage(index, false); break;
        case ID_MSG_DELETE_AFTER: if (index >= 0) DeleteMessage(index, true); break;
        default:
            if (e.GetId() >= ID_BUFFER_FIRST && e.GetId() < ID_BUFFER_FIRST + static_cast<int>(BUF_COUNT)) {
                SwitchBuffer(e.GetId() - ID_BUFFER_FIRST);
                m_list->SetFocus();
            } else if (e.GetId() >= ID_EFFORT_FIRST && e.GetId() <= ID_EFFORT_LAST) {
                int i = e.GetId() - ID_EFFORT_FIRST;
                std::vector<std::string> levels = EffortLevels();
                if (i == 0) SetEffort(std::string());
                else if (i - 1 < static_cast<int>(levels.size())) SetEffort(levels[i - 1]);
            } else if (e.GetId() >= ID_MODE_FIRST && e.GetId() <= ID_MODE_LAST) {
                auto modes = PermissionChoices();
                int i = e.GetId() - ID_MODE_FIRST;
                if (i < static_cast<int>(modes.size())) SetPermission(modes[i].first);
            } else {
                e.Skip();
            }
            break;
    }
}

void ConversationFrame::OnCharHook(wxKeyEvent& e) {
    if (e.GetKeyCode() == WXK_ESCAPE && !e.HasAnyModifiers()) {
        if (m_running) Stop();
        else Close();
        return;
    }
    // Enter on a message opens it whole, in a read-only box. Caught here: the
    // window's own keyboard handling can take Enter before the list sees it.
    if ((e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER) && !e.HasAnyModifiers() &&
        wxWindow::FindFocus() == m_list && SelectedMessage() >= 0) {
        ViewMessage(SelectedMessage());
        return;
    }
    e.Skip();
}

void ConversationFrame::ShowActions() {
    wxMenu menu;
    if (m_running) menu.Append(ID_STOP, "S&top responding\tEscape");
    menu.Append(ID_CHANGE_MODEL, "Change &model...\tCtrl+M");
    // Reasoning effort, for models that have it.
    std::vector<std::string> levels = EffortLevels();
    if (!levels.empty()) {
        auto* effort = new wxMenu();
        const std::string& current = m_conv.settings.reasoningEffort;
        effort->AppendRadioItem(ID_EFFORT_FIRST, "&Default (" + EffortName(AppSettings().general.reasoningEffort) + ")");
        for (size_t i = 0; i < levels.size() && ID_EFFORT_FIRST + 1 + static_cast<int>(i) <= ID_EFFORT_LAST; i++) {
            effort->AppendRadioItem(ID_EFFORT_FIRST + 1 + static_cast<int>(i), EffortName(levels[i]));
            if (levels[i] == current) effort->Check(ID_EFFORT_FIRST + 1 + static_cast<int>(i), true);
        }
        if (current.empty()) effort->Check(ID_EFFORT_FIRST, true);
        menu.AppendSubMenu(effort, "Reasoning e&ffort (Ctrl+Shift+E for the next)");
    }
    // What runs without asking: Claude Code's permission modes, or FastChat's setting.
    std::vector<std::pair<std::string, wxString>> modes = PermissionChoices();
    if (!modes.empty()) {
        auto* mode = new wxMenu();
        std::string current = CurrentPermission();
        for (size_t i = 0; i < modes.size() && ID_MODE_FIRST + static_cast<int>(i) <= ID_MODE_LAST; i++) {
            mode->AppendRadioItem(ID_MODE_FIRST + static_cast<int>(i), modes[i].second);
            if (modes[i].first == current) mode->Check(ID_MODE_FIRST + static_cast<int>(i), true);
        }
        wxString title = UsesClaudeCode() ? "Permission mo&de (Ctrl+Shift+M for the next)"
                         : m_conv.type == ConversationType::Computer ? "Actions without as&king (Ctrl+Shift+M for the next)"
                                                                     : "Comman&ds (Ctrl+Shift+M for the next)";
        menu.AppendSubMenu(mode, title);
    }
    menu.Append(ID_CHAT_SETTINGS, "Conversation &settings...\tCtrl+Shift+,");
    menu.Append(ID_REGENERATE, "&Regenerate the last response\tCtrl+R");
    menu.Append(ID_COMPACT, "Com&pact the conversation\tCtrl+K");
    menu.Append(ID_ACTIVITY, "Running &tools and agents...\tCtrl+T");
    menu.Append(ID_ATTACH, "Attac&h files...\tCtrl+Shift+F");
    auto* show = new wxMenu();
    for (int i = 0; i < BUF_COUNT; i++) {
        show->AppendRadioItem(ID_BUFFER_FIRST + i, kBuffers[i].name);
        if (i == m_buffer) show->Check(ID_BUFFER_FIRST + i, true);
    }
    menu.AppendSubMenu(show, "S&how (Left and Right in the messages)");
    menu.AppendSeparator();
    menu.Append(ID_SPEAK_LAST, "S&peak the last response\tCtrl+Shift+R");
    menu.Append(ID_STOP_SPEECH, "Stop spea&king\tCtrl+Shift+S");
    menu.Append(ID_COPY_LAST, "&Copy the last response\tCtrl+Shift+C");
    menu.AppendSeparator();
    menu.Append(ID_RENAME, "Re&name...\tF2");
    menu.Append(ID_INFO, "Conversation &information\tCtrl+I");
    menu.Append(ID_ACCOUNT, "&Account and credits...\tCtrl+Shift+A");
    menu.Append(ID_EXPORT, "&Export...\tCtrl+E");
    if (!m_conv.folder.empty()) menu.Append(ID_OPEN_FOLDER, "Open &folder");
    menu.Append(ID_CLEAR, "C&lear all messages...");
    menu.AppendSeparator();
    menu.Append(ID_GLOBAL_SETTINGS, "FastChat setti&ngs...\tCtrl+,");
    menu.Append(ID_CLOSE, "Cl&ose\tCtrl+W");
    PopupMenu(&menu, m_actions->GetPosition() + wxPoint(0, m_actions->GetSize().y));
}

void ConversationFrame::ShowMessageMenu() {
    int index = SelectedMessage();
    if (index < 0) return;
    const Message& m = m_messages[index];
    wxMenu menu;
    menu.Append(ID_MSG_VIEW, "&View\tEnter");
    menu.Append(ID_MSG_COPY, "&Copy\tCtrl+C");
    if (!ExtractCodeBlocks(m.content).empty()) menu.Append(ID_MSG_COPY_CODE, "Copy c&ode blocks");
    menu.Append(ID_MSG_SPEAK, "&Speak");
    const Message* thinker = m.role == Role::Tool ? CallerOf(index) : &m;
    if (thinker && thinker->role == Role::Assistant && !thinker->reasoning.empty()) {
        menu.Append(ID_MSG_THINKING, "Show &thinking");
    }
    menu.Append(ID_MSG_DETAILS, "D&etails");
    if (m.role == Role::User) menu.Append(ID_MSG_EDIT, "&Edit and resend");
    if (m.role == Role::Assistant) menu.Append(ID_MSG_REGENERATE, "&Regenerate from here");
    menu.AppendSeparator();
    menu.Append(ID_MSG_DELETE, "&Delete\tDel");
    menu.Append(ID_MSG_DELETE_AFTER, "Delete this and &everything after\tShift+Del");
    wxRect rect;
    wxPoint pos(0, 0);
    if (m_list->GetSelection() >= 0) {
        // Below the selected row, roughly.
        int itemHeight = m_list->GetCharHeight() + 4;
        pos = wxPoint(10, std::min((m_list->GetSelection() - m_list->GetTopItem() + 1) * itemHeight, m_list->GetSize().y));
    }
    m_list->PopupMenu(&menu, pos);
}

void ConversationFrame::ViewMessage(int index) {
    const Message& m = m_messages[index];
    std::string text;
    wxString title;
    switch (m.role) {
        case Role::User:
            title = "Your message";
            text = m.content;
            if (!m.images.empty()) {
                std::string with = AttachmentsSuffix(m);  // ", with pic.png and a.pdf"
                text += "\n\nAttached: " + with.substr(std::string(", with ").size()) + ".";
            }
            break;
        case Role::System:
            if (GetNoteKind(m) == NoteKind::Error) {
                title = "Error";
                text = m.content + "\n\nDetails:\n" + m.providerData["fastchat"].value("details", std::string("(none)"));
            } else if (GetNoteKind(m) == NoteKind::Compaction) {
                title = "Summary";
                text = m.content;
            } else if (std::string summary = AgentSummary(m); !summary.empty()) {
                title = "Summary";
                text = m.content + "\n\n" + summary;
            } else {
                title = "Note";
                text = m.content;
            }
            break;
        case Role::Assistant:
            title = U(AssistantName(m));
            text = m.content;
            if (!m.toolCalls.empty()) {
                text += text.empty() ? "" : "\n\n";
                text += "Tool calls:\n";
                for (const auto& c : m.toolCalls) text += "- " + DescribeToolCall(c) + "\n";
            }
            if (text.empty() && !m.reasoning.empty()) text = "Thinking:\n" + m.reasoning;
            break;
        case Role::Tool: {
            std::string command = IsCommandToolName(m.toolName) ? CommandOf(index) : std::string();
            if (!command.empty()) {
                title = "Command";
                text = "Command: " + command + "\n\n" + m.content;
            } else {
                title = "Tool: " + U(m.toolName);
                text = m.reasoning + "\n\n" + m.content;
            }
            if (!m.images.empty()) text += "\n\n(A screenshot went to the model with this result.)";
            break;
        }
    }
    ShowTextDialog(this, title, U(text));
}

void ConversationFrame::ViewThinking(int index) {
    const Message* caller = m_messages[index].role == Role::Tool ? CallerOf(index) : &m_messages[index];
    if (!caller) return;
    const Message& m = *caller;
    if (m.reasoning.empty()) {
        SetStatus("This message has no thinking");
        return;
    }
    ShowTextDialog(this, "Thinking: " + U(AssistantName(m)), U(m.reasoning));
}

void ConversationFrame::MessageDetails(int index) {
    const Message& m = m_messages[index];
    std::string t;
    t += "Sent: " + FormatLocalTime(m.createdAt, true) + "\n";
    if (m.role == Role::Assistant) {
        const ProviderConfig* p = AppSettings().FindProvider(m.providerId);
        t += "Model: " + m.model + "\n";
        if (p) t += "Provider: " + p->name + "\n";
        if (m.durationMs) t += "Took: " + std::to_string(m.durationMs / 1000) + "." + std::to_string((m.durationMs / 100) % 10) + " seconds\n";
        if (m.usage.HasTokens()) {
            t += "Input tokens: " + FormatThousands(m.usage.inputTokens);
            if (m.usage.cachedInputTokens) t += " (" + FormatThousands(m.usage.cachedInputTokens) + " from cache)";
            if (m.usage.cacheWriteTokens) t += " (" + FormatThousands(m.usage.cacheWriteTokens) + " written to cache)";
            t += "\nOutput tokens: " + FormatThousands(m.usage.outputTokens);
            if (m.usage.reasoningTokens) t += " (" + FormatThousands(m.usage.reasoningTokens) + " thinking)";
            t += "\n";
            if (m.durationMs > 0 && m.usage.outputTokens > 0) {
                char speed[64];
                std::snprintf(speed, sizeof(speed), "%.1f", m.usage.outputTokens * 1000.0 / m.durationMs);
                t += std::string("Speed: ") + speed + " tokens a second\n";
            }
        }
        if (m.usage.cost >= 0) t += "Cost: " + FormatMoney(m.usage.cost) + "\n";
        if (!m.stopReason.empty()) t += "Stop reason: " + m.stopReason + "\n";
        if (!m.toolCalls.empty()) {
            t += "\nTool calls:\n";
            for (const auto& c : m.toolCalls) t += "- " + c.name + " " + c.arguments + "\n";
        }
    }
    if (m.role == Role::Tool) t += "Tool: " + m.toolName + (m.toolError ? " (failed)" : "") + "\n";
    t += "Characters: " + FormatThousands(static_cast<int64_t>(Utf8ToWide(m.content).size())) + "\n";
    ShowTextDialog(this, "Message details", U(t));
}

void ConversationFrame::CopyMessage(int index) {
    const Message& m = m_messages[index];
    std::string text = m.content.empty() && m.role == Role::Assistant ? m.reasoning : m.content;
    if (CopyToClipboard(text)) SetStatus("Copied");
}

void ConversationFrame::CopyCodeBlocks(int index) {
    auto blocks = ExtractCodeBlocks(m_messages[index].content);
    std::string all;
    for (const auto& b : blocks) all += (all.empty() ? "" : "\n") + b;
    if (!blocks.empty() && CopyToClipboard(all)) {
        SetStatus(wxString::Format("Copied %zu code block%s", blocks.size(), blocks.size() == 1 ? "" : "s"));
    }
}

void ConversationFrame::SpeakMessage(int index) {
    const Message& m = m_messages[index];
    SpeakOnRequest(m.role == Role::Tool ? m.reasoning + ". " + m.content : m.content, &m_conv.settings);
}

void ConversationFrame::DeleteMessage(int index, bool andAfter) {
    if (m_running) {
        SetStatus("Stop the response before deleting messages");
        wxBell();
        return;
    }
    // A tool call and its results go together: providers refuse one without the other.
    int first = index, last = index;
    if (m_messages[index].role == Role::Tool) {
        while (first > 0 && m_messages[first].role == Role::Tool) first--;
    }
    if (m_messages[first].role == Role::Assistant && !m_messages[first].toolCalls.empty()) {
        last = first;
        while (last + 1 < static_cast<int>(m_messages.size()) && m_messages[last + 1].role == Role::Tool) last++;
    }
    if (andAfter) last = static_cast<int>(m_messages.size()) - 1;
    int count = last - first + 1;
    if (AppSettings().general.confirmDeletes) {
        wxString question = count == 1 ? wxString("Delete this message?")
                                       : wxString::Format("Delete these %d messages?", count);
        if (!AskYesNo(this, question, "Delete")) return;
    }
    for (int i = first; i <= last; i++) AppDatabase().DeleteMessage(m_messages[i].id);
    m_messages.erase(m_messages.begin() + first, m_messages.begin() + last + 1);
    FillList(std::min(first, static_cast<int>(m_messages.size()) - 1));
    NotifyEvent(EventId::MessageDeleted, MakeContext(), &m_conv.settings);
    UpdateStatusBar();
    m_main->ConversationChanged(m_conv.id);
}

void ConversationFrame::EditMessage(int index) {
    if (m_running) return;
    const Message m = m_messages[index];
    if (index + 1 < static_cast<int>(m_messages.size()) && AppSettings().general.confirmDeletes &&
        !AskYesNo(this, "Editing this message removes it and everything after it. Continue?", "Edit and resend")) {
        return;
    }
    for (size_t i = index; i < m_messages.size(); i++) AppDatabase().DeleteMessage(m_messages[i].id);
    m_messages.erase(m_messages.begin() + index, m_messages.end());
    FillList(static_cast<int>(m_messages.size()) - 1);
    m_input->SetValue(U(m.content));
    // Its images and PDFs come back as attachments.
    m_attachments.clear();
    for (const auto& img : m.images) {
        Attachment a;
        a.name = img.name.empty() ? (img.IsPdf() ? std::string("document.pdf") : std::string("image")) : img.name;
        a.mediaType = img.mediaType;
        a.data = Base64Decode(img.base64);
        m_attachments.push_back(a);
    }
    UpdateAttachments();
    m_input->SetInsertionPointEnd();
    m_input->SetFocus();
    UpdateStatusBar();
}

void ConversationFrame::RegenerateFrom(int index) {
    if (m_running) return;
    // Back to the message that asked for this response.
    while (index > 0 && m_messages[index].role != Role::Assistant) index--;
    int start = index;
    while (start > 0 && m_messages[start - 1].role != Role::User) start--;
    if (start <= 0) start = index;
    for (size_t i = start; i < m_messages.size(); i++) AppDatabase().DeleteMessage(m_messages[i].id);
    m_messages.erase(m_messages.begin() + start, m_messages.end());
    FillList(static_cast<int>(m_messages.size()) - 1);
    if (m_messages.empty() || m_messages.back().role != Role::User) {
        SetStatus("There is no message to respond to");
        return;
    }
    StartTurn();
}

void ConversationFrame::Regenerate() {
    for (int i = static_cast<int>(m_messages.size()) - 1; i >= 0; i--) {
        if (m_messages[i].role == Role::User) {
            if (i + 1 < static_cast<int>(m_messages.size())) {
                RegenerateFrom(i + 1);
            } else if (!m_running) {
                StartTurn();
            }
            return;
        }
    }
    SetStatus("There is nothing to regenerate");
}

// ---------------------------------------------------------------------------
// Reasoning effort and permissions, changed on the fly
// ---------------------------------------------------------------------------

bool ConversationFrame::UsesClaudeCode() const {
    ProviderConfig provider;
    std::string model, error;
    return m_conv.type == ConversationType::Code && ResolveModel(provider, model, error) && provider.kind == "claude_code";
}

std::vector<std::string> ConversationFrame::EffortLevels() const {
    ProviderConfig provider;
    std::string model, error;
    if (!ResolveModel(provider, model, error)) return {};
    ModelInfo info;
    bool known = AppProviderCache().FindModel(provider.id, model, info);
    std::vector<std::string> levels = EffortLevelsFor(provider.kind, model, known ? &info : nullptr);
    // The conversation's own, even where it would not be offered now (another model).
    const std::string& own = m_conv.settings.reasoningEffort;
    if (!levels.empty() && !own.empty() && std::find(levels.begin(), levels.end(), own) == levels.end()) levels.push_back(own);
    return levels;
}

void ConversationFrame::SetEffort(const std::string& key) {
    m_conv.settings.reasoningEffort = key;
    SaveConversation();
    wxString name = key.empty() ? "default (" + EffortName(AppSettings().general.reasoningEffort) + ")" : EffortName(key);
    wxString said = "Reasoning effort " + name + (m_running ? ", from the next message" : "");
    SetStatus(said);
    AppSpeech().Announce(S(said));
}

void ConversationFrame::NextEffort() {
    std::vector<std::string> levels = EffortLevels();
    if (levels.empty()) {
        SetStatus("This model has no reasoning effort to set");
        AppSpeech().Announce("This model has no reasoning effort to set");
        return;
    }
    // Default, then each level, then default again.
    const std::string& current = m_conv.settings.reasoningEffort;
    auto it = std::find(levels.begin(), levels.end(), current);
    if (current.empty()) SetEffort(levels.front());
    else if (it == levels.end() || it + 1 == levels.end()) SetEffort(std::string());
    else SetEffort(*(it + 1));
}

std::string ConversationFrame::EffectiveApproval() const {
    const GeneralSettings& g = AppSettings().general;
    if (!m_conv.settings.commandApproval.empty()) return m_conv.settings.commandApproval;
    return m_conv.type == ConversationType::Computer ? g.computerApproval : g.commandApproval;
}

wxString ConversationFrame::PermissionName(const std::string& key) const {
    if (UsesClaudeCode()) {
        if (key == "default") return "Ask before edits and commands";
        if (key == "acceptEdits") return "Accept edits, ask before commands";
        if (key == "plan") return "Plan first (only reads, until you approve a plan)";
        if (key == "auto") return "Auto (Claude Code decides what needs asking)";
        if (key == "dontAsk") return "Don't ask (refuse what is not allowed already)";
        if (key == "bypassPermissions") return "Allow everything (bypass permissions)";
    }
    ProviderConfig provider;
    std::string model, error;
    if (m_conv.type == ConversationType::Code && ResolveModel(provider, model, error) && provider.kind == "codex") {
        if (key == "ask") return "Ask for additional access";
        if (key == "auto") return "Run in workspace, ask for extra access";
        if (key == "deny") return "Read-only sandbox";
        if (key == "plan") return "Plan first (read-only)";
    }
    bool computer = m_conv.type == ConversationType::Computer;
    if (key == "ask") return computer ? "Ask before each action" : "Ask each time";
    if (key == "auto") return computer ? "Act without asking" : "Run without asking";
    if (key == "deny") return computer ? "Only look, never act" : "Never run commands";
    return U(key);
}

std::vector<std::pair<std::string, wxString>> ConversationFrame::PermissionChoices() const {
    std::vector<std::pair<std::string, wxString>> choices;
    if (m_conv.type == ConversationType::Chat) return choices;
    const GeneralSettings& g = AppSettings().general;
    std::string global = m_conv.type == ConversationType::Computer ? g.computerApproval : g.commandApproval;
    if (UsesClaudeCode()) {
        // "Default": as FastChat's Commands setting has it (Run without asking:
        // edits accepted, and FastChat allows the rest).
        std::string setting = EffectiveApproval();
        wxString name = setting == "auto" ? "Run without asking" : setting == "deny" ? "Never run commands" : "Ask each time";
        choices.emplace_back("", "&Default (" + name + ", from the settings)");
        for (const char* key : {"default", "acceptEdits", "plan", "auto", "dontAsk", "bypassPermissions"}) {
            choices.emplace_back(key, PermissionName(key));
        }
        return choices;
    }
    choices.emplace_back("", "&Default (" + PermissionName(global) + ")");
    for (const char* key : {"ask", "auto", "deny"}) choices.emplace_back(key, PermissionName(key));
    ProviderConfig provider;
    std::string model, error;
    if (m_conv.type == ConversationType::Code && ResolveModel(provider, model, error) && provider.kind == "codex")
        choices.emplace_back("plan", PermissionName("plan"));
    return choices;
}

std::string ConversationFrame::CurrentPermission() const {
    return UsesClaudeCode() ? m_conv.settings.agentMode : m_conv.settings.commandApproval;
}

void ConversationFrame::SetPermission(const std::string& key) {
    bool claude = UsesClaudeCode();
    if (claude) m_conv.settings.agentMode = key;
    else m_conv.settings.commandApproval = key;
    SaveConversation();
    wxString name;
    for (const auto& [k, label] : PermissionChoices()) {
        if (k == key) name = label;
    }
    name.Replace("&", "");
    wxString said = (claude ? "Mode: " : m_conv.type == ConversationType::Computer ? "Actions: " : "Commands: ") + name;
    if (m_running && claude) {
        // Claude Code switches now; "Default" is the mode FastChat's setting gives.
        std::string mode = key;
        if (mode.empty()) mode = EffectiveApproval() == "auto" ? "acceptEdits" : "default";
        m_runner->SetAgentMode(mode);
    }
    SetStatus(said);
    AppSpeech().Announce(S(said));
}

void ConversationFrame::NextPermission() {
    if (PermissionChoices().empty()) {
        SetStatus("Chat conversations run nothing");
        AppSpeech().Announce("Chat conversations run nothing");
        return;
    }
    // Like Claude Code's Shift+Tab: ask, accept edits, plan, auto, and around.
    std::vector<std::string> cycle;
    std::string current = CurrentPermission();
    if (UsesClaudeCode()) {
        cycle = {"default", "acceptEdits", "plan", "auto"};
        if (current.empty()) current = EffectiveApproval() == "auto" ? "acceptEdits" : "default";
    } else {
        cycle = {"ask", "auto", "deny"};
        if (current.empty()) current = EffectiveApproval();
    }
    auto it = std::find(cycle.begin(), cycle.end(), current);
    SetPermission(it == cycle.end() || it + 1 == cycle.end() ? cycle.front() : *(it + 1));
}

void ConversationFrame::ChangeModel() {
    std::string p = m_conv.settings.providerId, m = m_conv.settings.model;
    if (!PickModel(this, p, m, true)) return;
    m_conv.settings.providerId = p;
    m_conv.settings.model = m;
    SaveConversation();
    UpdateStatusBar();
    ProviderConfig provider;
    std::string model, error;
    if (ResolveModel(provider, model, error)) SetStatus("Using " + U(ModelDisplayName(provider.id, model)));
    m_main->ConversationChanged(m_conv.id);
}

void ConversationFrame::EditSettings() {
    Raise();
    Conversation copy = m_conv;
    if (!EditConversationSettings(this, copy)) return;
    m_conv = copy;
    SaveConversation();
    UpdateTitle();
    UpdateStatusBar();
    m_main->ConversationChanged(m_conv.id);
}

void ConversationFrame::SaveConversation() {
    Conversation fresh;
    if (AppDatabase().GetConversation(m_conv.id, fresh)) {
        fresh.title = m_conv.title;
        fresh.folder = m_conv.folder;
        fresh.settings = m_conv.settings;
        AppDatabase().UpdateConversation(fresh);
    }
}

void ConversationFrame::Rename() {
    wxTextEntryDialog dlg(this, "Name:", "Rename conversation", U(m_conv.title));
    if (dlg.ShowModal() != wxID_OK) return;
    m_conv.title = Trim(S(dlg.GetValue()));
    SaveConversation();
    UpdateTitle();
    m_main->ConversationChanged(m_conv.id);
}

void ConversationFrame::ShowInfo() {
    std::string t = (m_conv.title.empty() ? std::string("Untitled") : m_conv.title) + "\n";
    t += std::string(ConversationTypeName(m_conv.type)) + " conversation, created " + FormatLocalTime(m_conv.createdAt) + "\n";
    if (!m_conv.folder.empty()) t += "Folder: " + m_conv.folder + "\n";
    ProviderConfig provider;
    std::string model, error;
    if (ResolveModel(provider, model, error)) {
        ModelInfo info;
        AppProviderCache().FindModel(provider.id, model, info);
        t += "\nModel: " + DescribeModel(info) + "\nModel ID: " + model + "\nProvider: " + provider.name + "\n";
        if (provider.kind == "codex" && !m_conv.settings.codexSourceThread.empty())
            t += "Continued from Codex session: " + m_conv.settings.codexSourceThread + "\n";
        if (info.maxOutput) t += "Longest response: " + FormatThousands(info.maxOutput) + " tokens\n";
    } else {
        t += "\n" + error + "\n";
    }
    int users = 0, replies = 0, tools = 0;
    int64_t in = 0, out = 0, cached = 0, reasoning = 0;
    double cost = 0;
    bool anyCost = false;
    for (const auto& m : m_messages) {
        if (m.role == Role::User) users++;
        if (m.role == Role::Tool) tools++;
        if (m.role != Role::Assistant) continue;
        replies++;
        in += m.usage.inputTokens;
        out += m.usage.outputTokens;
        cached += m.usage.cachedInputTokens;
        reasoning += m.usage.reasoningTokens;
        if (m.usage.cost >= 0) {
            cost += m.usage.cost;
            anyCost = true;
        }
    }
    t += "\nMessages: " + std::to_string(users) + " from you, " + std::to_string(replies) + " responses";
    if (tools) t += ", " + std::to_string(tools) + " tool results";
    t += "\nTokens read: " + FormatThousands(in) + " (" + FormatThousands(cached) + " from cache)\n";
    t += "Tokens written: " + FormatThousands(out) + " (" + FormatThousands(reasoning) + " thinking)\n";
    if (anyCost) t += "Cost: " + FormatMoney(cost) + "\n";
    t += "\nStatus bar: " + m_statusText + "\n";
    for (int i = 1; i < 5; i++) {
        std::string field = S(GetStatusBar()->GetStatusText(i));
        if (!field.empty()) t += field + "\n";
    }
    ShowTextDialog(this, "Conversation information", U(t));
}

void ConversationFrame::Export() {
    wxString name = U(m_conv.title.empty() ? std::string("conversation") : m_conv.title);
    for (const char* bad : {"/", "\\", ":", "*", "?", "\"", "<", ">", "|"}) name.Replace(bad, "-");
    wxFileDialog dlg(this, "Export conversation", "", name + ".txt", "Text files (*.txt)|*.txt|Markdown (*.md)|*.md",
                     wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    if (WriteFileText(S(dlg.GetPath()), ConversationToText(m_conv, m_messages))) SetStatus("Exported");
    else ShowError(this, "The file could not be written.");
}

void ConversationFrame::ClearMessages() {
    if (m_running || m_messages.empty()) return;
    if (!AskYesNo(this, "Delete every message in this conversation?", "Clear")) return;
    AppDatabase().DeleteAllMessages(m_conv.id);
    m_messages.clear();
    FillList();
    UpdateStatusBar();
    m_main->ConversationChanged(m_conv.id);
}

void ConversationFrame::Stop() {
    if (!m_running) return;
    m_runner->Stop();
    SetStatus("Stopping");
}

void ConversationFrame::SpeakLastResponse() {
    for (auto it = m_messages.rbegin(); it != m_messages.rend(); ++it) {
        if (it->role == Role::Assistant && !it->content.empty()) {
            SpeakOnRequest(it->content, &m_conv.settings);
            return;
        }
    }
    if (m_running && !m_streamText.empty()) SpeakOnRequest(m_streamText, &m_conv.settings);
}

void ConversationFrame::CopyLastResponse() {
    for (auto it = m_messages.rbegin(); it != m_messages.rend(); ++it) {
        if (it->role == Role::Assistant && !it->content.empty()) {
            if (CopyToClipboard(it->content)) SetStatus("Copied the last response");
            return;
        }
    }
}

void ConversationFrame::FocusInput() {
    m_input->SetFocus();
}

void ConversationFrame::ConversationUpdated(const Conversation& c) {
    m_conv.title = c.title;
    m_conv.pinned = c.pinned;
    UpdateTitle();
}

void ConversationFrame::SettingsChanged() {
    FillList(SelectedMessage());  // the times may be shown another way
    UpdateStatusBar();
}

void ConversationFrame::CloseSilently() {
    ReleaseStopHotkey();
    m_silentClose = true;
    m_runner->SetListener(nullptr);
    m_runner->Stop();
    Destroy();
}

void ConversationFrame::OnClose(wxCloseEvent& e) {
    if (m_running && e.CanVeto()) {
        if (!AskYesNo(this, "A response is still arriving. Stop it and close?", "Close")) {
            e.Veto();
            return;
        }
    }
    m_runner->SetListener(nullptr);
    m_runner->Stop();
    m_timer.Stop();
    ReleaseStopHotkey();
    if (!IsMaximized() && !IsIconized()) {
        AppSettings().windowState["conversation"] = {{"w", GetSize().x}, {"h", GetSize().y}};
    }
    if (!m_silentClose && GetMainFrame()) GetMainFrame()->ConversationClosed(m_conv.id);
    Destroy();
}
