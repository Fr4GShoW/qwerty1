// db.hpp — SQLite data layer, ported 1:1 from the Python `class DB` in ticket_app.py.
// Schema and column order are kept identical so this binary can open an
// existing tickets.db produced by the Python app (and vice-versa).
#pragma once
#include <string>
#include <vector>
#include <mutex>
#include <cstdint>

struct sqlite3;

namespace app {

struct Ticket {
    int id = 0;
    std::string title, description, status = "open", priority = "medium";
    std::string created_by, assigned_to, workplace, slack_msg_id;
    std::string created_at, updated_at, closed_at, resolution;
};

struct TaskItem {
    int id = 0;
    std::string title, description, status = "pending";
    std::string created_by, assigned_to;
    std::string created_at, started_at, completed_at, notes;
};

struct TicketLog {
    int id = 0, ticket_id = 0;
    std::string action, user_name, timestamp, notes;
};

struct DailyReportRow {
    int id = 0;
    std::string user_name, report_date, content, created_at;
};

struct NotificationRow {
    int id = 0;
    std::string to_user, message, created_at;
    int read = 0;
};

struct AttachmentRow {
    int id = 0;
    std::string filename;
    std::vector<uint8_t> data;
    std::string uploaded_by, uploaded_at;
};

struct CountPair { std::string key; int count = 0; };

struct StatsResult {
    int total = 0, closed = 0;
    std::vector<CountPair> by_user;
    std::vector<CountPair> by_workplace;
};

class Database {
public:
    explicit Database(const std::string& path);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // True when this DB lives on the shared network path (K:/Inventory/...)
    // rather than a local single-machine fallback. Purely informational —
    // shown in Settings so it's obvious whether a given machine is actually
    // sharing data with the rest of the team or working in isolation.
    bool is_networked() const { return networked_; }

    // ── auth ────────────────────────────────────────────────────────────
    bool check_login(const std::string& name, const std::string& pw);
    void change_password(const std::string& name, const std::string& new_pw);

    // ── tickets ─────────────────────────────────────────────────────────
    std::vector<Ticket> get_tickets(const std::string& status = "", const std::string& assigned_to = "");
    // Tickets created by OR assigned to `user`, created on calendar day `ymd` (YYYY-MM-DD).
    std::vector<Ticket> get_tickets_for_user_on_date(const std::string& user, const std::string& ymd);
    std::vector<Ticket> get_tickets_in_month(const std::string& yyyymm);
    bool get_ticket(int id, Ticket& out);

    int create_ticket(const std::string& title, const std::string& desc, const std::string& created_by,
                       const std::string& workplace = "", const std::string& priority = "medium",
                       const std::string& slack_msg_id = "", const std::string& assigned_to = "");
    void assign_ticket(int ticket_id, const std::string& assigned_to, const std::string& by_user);
    void close_ticket(int ticket_id, const std::string& by_user, const std::string& resolution);
    void update_ticket(int ticket_id, const std::string& title, const std::string& description, const std::string& by_user);
    void reassign_ticket_any(int ticket_id, const std::string& assigned_to, const std::string& by_user);
    // Backfill an auto-detected workplace onto a ticket that has none set yet.
    void set_workplace_if_missing(int ticket_id, const std::string& workplace);
    std::vector<TicketLog> get_logs(int ticket_id = 0); // 0 == all

    // ── daily reports ───────────────────────────────────────────────────
    void save_daily_report(const std::string& user_name, const std::string& content);
    std::vector<DailyReportRow> get_daily_reports(const std::string& start = "", const std::string& end = "",
                                                   const std::string& user = "");

    // ── notifications ───────────────────────────────────────────────────
    std::vector<NotificationRow> get_unread_notifications(const std::string& user);
    void mark_notifications_read(const std::string& user);
    void add_notification(const std::string& to_user, const std::string& message);
    long long max_notification_id_for(const std::string& user);

    // ── stats / workplaces ──────────────────────────────────────────────
    StatsResult get_stats(const std::string& month = "");
    std::vector<std::string> get_workplaces();

    // ── attachments ─────────────────────────────────────────────────────
    void add_attachment(int ticket_id, const std::string& filename, const std::vector<uint8_t>& data,
                         const std::string& uploaded_by);
    std::vector<AttachmentRow> get_attachments(int ticket_id);
    bool has_attachments(int ticket_id);
    bool ticket_exists_for_slack(const std::string& slack_ts);
    std::string highest_slack_ts();

    // ── tasks ───────────────────────────────────────────────────────────
    int create_task(const std::string& title, const std::string& desc, const std::string& created_by,
                     const std::string& assigned_to = "", const std::string& notes = "");
    std::vector<TaskItem> get_tasks(const std::string& status = "", const std::string& assigned_to = "");
    bool get_task(int id, TaskItem& out);
    void start_task(int task_id, const std::string& by_user);
    void complete_task(int task_id, const std::string& by_user, const std::string& notes = "");
    void assign_task(int task_id, const std::string& assigned_to, const std::string& by_user);

    // ── maintenance ─────────────────────────────────────────────────────
    void archive_all_tickets();
    void clean_history(const std::string& mode = "closed_old", int days = 90);

private:
    void init_schema();
    void exec(const std::string& sql);
    sqlite3* db_ = nullptr;
    std::mutex mtx_; // serialize access across UI + background polling threads
    std::string path_;
    bool networked_ = false;
};

} // namespace app
