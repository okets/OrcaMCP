#include "OrcaMCPQuit.hpp"
#include "OrcaMCPNextSteps.hpp"

#include <algorithm>

namespace Slic3r { namespace GUI { namespace OrcaMCP {

namespace {

// 'A', 'B' and 'C'
std::string quoted_list(const std::vector<std::string>& titles)
{
    std::string list;
    for (size_t i = 0; i < titles.size(); ++i) {
        if (i > 0)
            list += i + 1 == titles.size() ? " and " : ", ";
        list += "'" + titles[i] + "'";
    }
    return list;
}

// `lines` one per line.
std::string lines_of(const std::vector<std::string>& lines)
{
    std::string joined;
    for (const std::string& line : lines)
        joined += (joined.empty() ? "" : "\n") + line;
    return joined;
}

const char* const k_system_dialog =
    "a system dialog (a file chooser, an alert, a colour or font panel), which the app cannot close itself";
const char* const k_untracked_loop = "a modal window the app cannot identify, and so cannot close";

// What is open, for a message: the app's dialogs by name, then the ones it cannot close.
std::string describe(const ModalState& modal)
{
    std::vector<std::string> parts;
    if (!modal.titles().empty())
        parts.push_back("the dialog " + quoted_list(modal.titles()));
    if (modal.system_dialog_open())
        parts.push_back(k_system_dialog);
    if (modal.untracked_modal_loop())
        parts.push_back(k_untracked_loop);
    std::string text;
    for (size_t i = 0; i < parts.size(); ++i)
        text += (i > 0 ? ", and " : "") + parts[i];
    return text;
}

bool                       g_closing_dialogs_to_quit = false;
int                        g_restore_prompts_open    = 0;
std::function<void(bool)> g_restore_answer; // the open prompt's Yes or No
bool                       g_restore_by_agent = false; // answer_restore_prompt gave the answer
std::optional<AgentRestore> g_agent_restore;         // what that answer left, once carried out
std::optional<std::string> g_quit_failure;

} // namespace

bool ModalState::system_dialog_open() const
{
    return std::any_of(dialogs.begin(), dialogs.end(), [](const Dialog& dialog) { return dialog.system; });
}

std::vector<std::string> ModalState::titles() const
{
    std::vector<std::string> out;
    for (const Dialog& dialog : dialogs)
        if (!dialog.system)
            out.push_back(dialog.title);
    return out;
}

void ModalStack::entered(std::uintptr_t key, std::string title, bool system)
{
    m_entries.push_back({key, {m_next_id++, std::move(title), system}});
}

void ModalStack::exited(std::uintptr_t key)
{
    // The most recent showing of that dialog: modal loops nest, so it is the innermost one of that key.
    auto it = std::find_if(m_entries.rbegin(), m_entries.rend(), [key](const Entry& entry) { return entry.key == key; });
    if (it != m_entries.rend())
        m_entries.erase(std::next(it).base());
}

std::vector<ModalState::Dialog> ModalStack::innermost_first() const
{
    std::vector<ModalState::Dialog> out;
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
        out.push_back(it->dialog);
    return out;
}

std::optional<std::uintptr_t> ModalStack::innermost_key(std::uint64_t id) const
{
    if (m_entries.empty() || m_entries.back().dialog.id != id)
        return std::nullopt;
    return m_entries.back().key;
}

Decline decline_answer(bool has_cancel_button, bool has_no_button, bool no_button_refuses)
{
    return !has_cancel_button && has_no_button && no_button_refuses ? Decline::no : Decline::cancel;
}

bool closing_dialogs_to_quit() { return g_closing_dialogs_to_quit; }
void set_closing_dialogs_to_quit(bool closing) { g_closing_dialogs_to_quit = closing; }


RestorePromptOpen::RestorePromptOpen(std::function<void(bool restore)> answer)
{
    ++g_restore_prompts_open;
    g_restore_answer = std::move(answer);
    g_restore_by_agent   = false;
    g_agent_restore.reset();
}
RestorePromptOpen::~RestorePromptOpen()
{
    --g_restore_prompts_open;
    g_restore_answer = nullptr;
}
bool restore_prompt_open() { return g_restore_prompts_open > 0; }

bool answer_restore_prompt(bool restore)
{
    if (!restore_prompt_open() || !g_restore_answer)
        return false;
    g_restore_by_agent = true;
    // Called once: the answer ends the prompt's modal loop.
    std::function<void(bool)> answer = std::move(g_restore_answer);
    g_restore_answer                 = nullptr;
    answer(restore);
    return true;
}

bool restore_answered_by_agent() { return g_restore_by_agent; }

void note_agent_restore_done(AgentRestore restore)
{
    g_restore_by_agent = false;
    g_agent_restore    = std::move(restore);
}

std::optional<AgentRestore> take_agent_restore()
{
    std::optional<AgentRestore> out = std::move(g_agent_restore);
    g_agent_restore.reset();
    return out;
}

std::optional<std::string> restore_refusal(bool prompt_open, bool restoring)
{
    if (prompt_open)
        return std::nullopt;
    if (restoring)
        return std::string("the answer given to the restore prompt is still being carried out; get_scene_info shows "
                           "the scene once it has");
    return std::string("the app is not asking to restore unsaved items: it asks only at startup, after a session "
                       "ended unexpectedly, and get_scene_info's open_dialogs names the prompt while it waits");
}

nlohmann::json restore_answer(const std::optional<AgentRestore>& restore, bool quitting, size_t objects, size_t plates,
                              const std::string& project_file)
{
    if (!restore) {
        nlohmann::json answer = {{"status", "restore_started"}, {"finished", false}};
        answer["message"]     = quitting ? "The app began quitting while the answer was carried out." :
                                           "The answer is still being carried out, past how long this call waits.";
        add_next_steps(answer, restore_next_steps(false, quitting));
        return answer;
    }
    // A restore that brought nothing back failed, with what the app said; one that did succeeded, its errors beside it
    // (load_answer's rule).
    nlohmann::json answer;
    if (!restore->restored) {
        answer = {{"status", "success"}, {"restored", false}, {"backup_deleted", restore->backup_deleted}};
        answer["message"] = restore->backup_deleted ? "The unsaved items were not restored, and their backup was deleted." :
                                                      "The unsaved items were not restored; the app kept their backup.";
    } else if (objects == 0) {
        answer = {{"status", "error"},
                  {"message", restore->errors.empty() ? "The restore brought back no objects." : lines_of(restore->errors)}};
    } else {
        answer = {{"status", "success"}, {"restored", true}, {"objects", objects}, {"plates", plates}};
        answer["project_file"] = project_file.empty() ? nlohmann::json(nullptr) : nlohmann::json(project_file);
    }
    if (!restore->notices.empty())
        answer["info_messages"] = restore->notices;
    if (!restore->errors.empty())
        answer["error_messages"] = restore->errors;
    return answer;
}

std::optional<std::string> pending_restore_refusal()
{
    if (!restore_prompt_open())
        return std::nullopt;
    return std::string("the app is asking whether to restore the unsaved items of a session that ended "
                       "unexpectedly, and this would lose its backup. Answer it first with restore_unsaved_items (restore: true "
                       "brings the items back, false deletes their backup; ask the user when you cannot tell which "
                       "they want), or call quit_app, which keeps the backup for the next launch");
}

std::optional<std::string> quit_refusal(const ModalState& modal, bool discard_changes, bool project_dirty)
{
    // What no answer can get past comes first.
    if (modal.system_dialog_open())
        return std::string("the app is showing ") + k_system_dialog + "; close it in the app, then call quit_app again";
    if (modal.untracked_modal_loop())
        return std::string("the app is showing ") + k_untracked_loop + "; close it in the app, then call quit_app again";
    if (!discard_changes && project_dirty)
        return std::string("project has unsaved changes; call save_project first or pass discard_changes=true");
    if (!discard_changes && !modal.titles().empty())
        return "a dialog is open in the app: " + quoted_list(modal.titles()) +
               "; answer it there, or pass discard_changes=true to close it unanswered";
    return std::nullopt;
}

std::vector<std::string> quit_notes(const ModalState& modal)
{
    std::vector<std::string> notes;
    for (const std::string& title : modal.titles())
        notes.push_back("The dialog '" + title + "' was open; it is closed unanswered, with its own No or Cancel.");
    return notes;
}

void add_open_dialogs(nlohmann::json& result, const ModalState& modal)
{
    result["open_dialogs"]         = modal.titles();
    result["system_dialog_open"]   = modal.system_dialog_open();
    result["untracked_modal_loop"] = modal.untracked_modal_loop();
}

std::optional<nlohmann::json> open_dialog_warning(const ModalState& modal)
{
    if (!modal.anything_open())
        return std::nullopt;
    return nlohmann::json{
        {"level", "warning"},
        {"type", "OpenDialog"},
        {"message", "The app is showing " + describe(modal) + ", waiting for the user. Tool calls still run while it "
                    "is open; quit_app closes the app's own dialogs unanswered."},
    };
}

static std::string quit_failure_text(const ModalState& still_open)
{
    return "quit_app could not close the app: " + describe(still_open) +
           " is still open 10 s after it was closed unanswered. The app is still running and its unsaved "
           "changes are kept; close the dialog in the app, then call quit_app again.";
}

void note_quit_failed(const ModalState& still_open) { g_quit_failure = quit_failure_text(still_open); }

void clear_quit_failure() { g_quit_failure.reset(); }

std::optional<nlohmann::json> quit_failed_warning()
{
    if (!g_quit_failure)
        return std::nullopt;
    return nlohmann::json{{"level", "error"}, {"type", "QuitFailed"}, {"message", *g_quit_failure}};
}

ModalUnwinder::ModalUnwinder(Hooks hooks, int max_turns) : m_hooks(std::move(hooks)), m_max_turns(max_turns) {}

ModalUnwinder::Hold ModalUnwinder::hold_back(std::function<void()> close)
{
    if (m_finished) { // a close after the last hold ended starts afresh
        m_turns    = 0;
        m_finished = false;
        m_ended.clear();
    }
    m_modal = m_hooks.modal_state();
    if (!m_modal.anything_open())
        return finish(Hold::go_on);
    if (m_turns >= m_max_turns)
        return finish(Hold::given_up);
    ++m_turns;
    end_innermost(m_modal);
    m_hooks.run_after_a_turn(std::move(close));
    return Hold::held;
}

// The hold is over: no turn of it is left to run. Its turn count stays readable until the next close.
ModalUnwinder::Hold ModalUnwinder::finish(Hold hold)
{
    if (m_turns > 0)
        m_hooks.cancel_turn();
    m_finished = true;
    return hold;
}

// Only the innermost, and only an app dialog: ending one under another leaves an invisible modal (wx
// hides it, but its loop does not return), and a system panel only the user can close. A dialog ended
// once is left to return from its modal loop.
void ModalUnwinder::end_innermost(const ModalState& modal)
{
    if (modal.dialogs.empty() || modal.dialogs.front().system)
        return;
    const std::uint64_t innermost = modal.dialogs.front().id;
    if (std::find(m_ended.begin(), m_ended.end(), innermost) != m_ended.end())
        return;
    m_ended.push_back(innermost);
    m_hooks.end_dialog(innermost);
}

bool session_end_closes_frame(const ModalState& modal) { return !modal.anything_open(); }

HoldLog hold_log(ModalUnwinder::Hold hold, int turns, const ModalState& modal)
{
    using Level = HoldLog::Level;
    switch (hold) {
    case ModalUnwinder::Hold::held:
        return {Level::info, turns == 1 ? "the close waits: the app is showing " + describe(modal) : std::string()};
    case ModalUnwinder::Hold::go_on:
        if (turns == 0)
            return {Level::debug, "nothing modal is open; the close goes on"};
        return {Level::info, "the open dialogs closed after " + std::to_string(turns) + " turn(s); the close goes on"};
    case ModalUnwinder::Hold::given_up: return {Level::error, quit_failure_text(modal)};
    }
    return {};
}

}}} // namespace Slic3r::GUI::OrcaMCP
