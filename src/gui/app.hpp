// app.hpp — main application state machine, ported from `class App(ctk.CTk)`.
// Immediate-mode (Dear ImGui) equivalent of the CustomTkinter screens:
// login, dashboard, tickets, tasks, Slack panel, stats, daily/monthly
// reports, settings. Background threads mirror the Python `.after()`
// polling jobs (notifications, Slack->ticket auto-create, daily autosave).
#pragma once
#include "db.hpp"
#include "slack_client.hpp"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#include <memory>

namespace app::gui {

enum class Screen {
    Login, Dashboard, Slack, Tickets, NewTicket, Tasks, NewTask,
    Stats, DailyReport, MonthlyReport, Settings
};

class App {
public:
    App();
    ~App();

    void render(); // called once per frame from main.cpp
    Database* database() { return db_.get(); }

private:
    // ── core state ──────────────────────────────────────────────────────
    std::unique_ptr<Database> db_;
    nlohmann::json config_;
    Screen screen_ = Screen::Login;

    std::mutex user_mtx_;
    std::string current_user_;              // guarded by user_mtx_
    std::string get_current_user();
    void set_current_user(const std::string& u);

    long long notif_startup_id_ = 0;
    std::string login_error_;
    int login_user_index_ = 0;
    std::vector<char> pw_buf_;

    // ── background workers ──────────────────────────────────────────────
    std::atomic<bool> running_{true};
    std::thread notif_thread_;
    std::thread slack_poll_thread_;
    std::thread autosave_thread_;
    void start_background_workers();
    void stop_background_workers();

    std::mutex popup_mtx_;
    std::deque<std::string> popup_queue_;   // notifications waiting to be shown as modal popups
    std::string active_popup_text_;
    bool popup_open_ = false;

    // ── navigation ──────────────────────────────────────────────────────
    void do_login(const std::string& user);
    void do_logout();
    void try_autologin();

    // ── screens ─────────────────────────────────────────────────────────
    void render_login();
    void render_sidebar();
    void render_dashboard();
    void render_slack();
    void render_tickets();
    void render_new_ticket();
    void render_tasks();
    void render_new_task();
    void render_stats();
    void render_daily_report();
    void render_monthly_report();
    void render_settings();

    // ── shared widgets ──────────────────────────────────────────────────
    void ticket_table(const char* id, std::vector<Ticket>& tickets, bool selectable = false,
                       std::vector<int>* selected_ids = nullptr);
    void task_table(const char* id, std::vector<TaskItem>& tasks);
    void render_ticket_detail_modal();
    void render_task_detail_modal();
    void render_notifications_popup();

    // ── ticket detail modal state ───────────────────────────────────────
    int detail_ticket_id_ = 0;
    bool open_detail_modal_ = false;
    std::vector<char> edit_title_buf_, edit_desc_buf_;
    bool show_edit_dialog_ = false;
    std::vector<char> close_problem_buf_, close_resolution_buf_;
    bool show_close_dialog_ = false;
    bool close_parent_after_subdialog_ = false;
    int reassign_user_index_ = 0;
    int assign_user_index_ = 0;
    std::string add_photo_error_;

    // ── task detail modal state ─────────────────────────────────────────
    int detail_task_id_ = 0;
    bool open_task_modal_ = false;
    std::vector<char> task_complete_notes_buf_;
    bool show_task_complete_dialog_ = false;
    int task_reassign_index_ = 0;

    // ── ticket list screen state ────────────────────────────────────────
    std::string ticket_filter_ = "all";
    std::vector<int> batch_selected_ids_;
    // batch-close sequential dialog
    std::vector<int> batch_close_queue_;
    int batch_close_total_ = 0, batch_close_done_ = 0;
    std::vector<char> batch_close_problem_buf_, batch_close_resolution_buf_;
    bool show_batch_close_dialog_ = false;

    // ── task list screen state ──────────────────────────────────────────
    std::string task_filter_ = "all";

    // ── new ticket form state ───────────────────────────────────────────
    std::vector<char> nt_title_, nt_desc_, nt_workplace_;
    int nt_priority_index_ = 1; // low, medium, high, critical
    int nt_assign_index_ = 0;   // 0 = unassigned

    // ── new task form state ─────────────────────────────────────────────
    std::vector<char> ntk_title_, ntk_desc_, ntk_notes_;
    int ntk_assign_index_ = 0;

    // ── slack screen state ──────────────────────────────────────────────
    std::vector<SlackMessage> slack_messages_;
    bool slack_loading_ = false;
    std::mutex slack_mtx_;
    void kick_off_slack_fetch();

    // Diagnostic trail for the background Slack->ticket auto-sync, so a
    // silent failure (wrong channel ID, bad token, network block) is
    // actually visible somewhere instead of just "nothing happens every
    // 30 seconds forever." Updated by the background thread, read by the
    // Slack screen.
    std::mutex slack_sync_log_mtx_;
    std::string slack_sync_last_result_;   // e.g. "OK: 2 new ticket(s)" or an error
    std::string slack_sync_last_time_;     // wall-clock HH:MM:SS of the last attempt
    int slack_sync_tickets_created_ = 0;   // running total this session, for a sanity check

    // Feedback for the manual "Create Ticket" / "Sync to Tickets" buttons —
    // these used to fail silently if db_->create_ticket() threw; now shown
    // as an explicit popup so a click always visibly does *something*.
    bool show_slack_action_popup_ = false;
    std::string slack_action_popup_text_;

    // ── config validation (win_user_map + Slack token format, checked at
    // startup; the Slack token is also live-checked against the real API
    // on a background thread so the UI thread never blocks on network) ──
    std::vector<std::string> config_warnings_;
    std::mutex slack_status_mtx_;
    SlackAuthStatus slack_auth_status_;
    bool slack_auth_checked_ = false;
    void kick_off_slack_auth_check();

    // ── daily report state ──────────────────────────────────────────────
    std::vector<char> daily_report_buf_;
    bool daily_report_loaded_for_today_ = false;

    // ── settings state ──────────────────────────────────────────────────
    std::vector<std::vector<char>> win_map_entries_; // one buffer per user, parallel to users_ordered()
    std::vector<char> old_pw_buf_, new_pw_buf_, new_pw2_buf_;
    std::string settings_message_;
    int clean_mode_index_ = 0;
    bool autorun_checked_ = false;

    // ── cached refresh timers (avoid re-querying SQLite every frame) ────
    double last_dashboard_refresh_ = -1e9;
    double last_tickets_refresh_ = -1e9;
    double last_tasks_refresh_ = -1e9;
    // Most recent successful DB read from any screen — drives the "Last
    // synced" indicator in the sidebar so people can see, at a glance,
    // whether they're actually seeing current shared data or something
    // stale (e.g. if the network drive dropped mid-session).
    double last_sync_time_ = -1e9;
    std::vector<Ticket> cached_dashboard_tickets_;
    std::vector<TaskItem> cached_dashboard_tasks_;
    std::vector<TicketLog> cached_activity_;
    std::vector<Ticket> cached_ticket_list_;
    std::vector<TaskItem> cached_task_list_;

    void switch_screen(Screen s);
};

} // namespace app::gui
