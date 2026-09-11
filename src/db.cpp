#include "db.hpp"
#include "util.hpp"
#include "common.hpp"
#include <sqlite3.h>
#include <stdexcept>
#include <sstream>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <array>

namespace app {

// ─────────────────────────────────────────────────────────────────────────
// Small RAII prepared-statement helper
// ─────────────────────────────────────────────────────────────────────────
namespace {

class Stmt {
public:
    Stmt(sqlite3* db, const std::string& sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st_, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("sqlite prepare failed: ") + sqlite3_errmsg(db) + " (" + sql + ")");
        }
    }
    ~Stmt() { if (st_) sqlite3_finalize(st_); }
    Stmt(const Stmt&) = delete;

    void bind(int idx, const std::string& v) { sqlite3_bind_text(st_, idx, v.c_str(), -1, SQLITE_TRANSIENT); }
    void bind(int idx, int v)                { sqlite3_bind_int(st_, idx, v); }
    void bind_null(int idx)                  { sqlite3_bind_null(st_, idx); }
    void bind(int idx, const std::vector<uint8_t>& blob) {
        if (blob.empty()) sqlite3_bind_blob(st_, idx, "", 0, SQLITE_TRANSIENT);
        else sqlite3_bind_blob(st_, idx, blob.data(), (int)blob.size(), SQLITE_TRANSIENT);
    }
    // bind a string, or NULL if empty (mirrors Python `None` for optional fields)
    void bind_opt(int idx, const std::string& v) {
        if (v.empty()) sqlite3_bind_null(st_, idx);
        else bind(idx, v);
    }

    bool step() {
        int rc = sqlite3_step(st_);
        if (rc == SQLITE_ROW) return true;
        if (rc == SQLITE_DONE) return false;
        throw std::runtime_error(std::string("sqlite step failed: ") + sqlite3_errmsg(db_));
    }

    std::string text(int col) const {
        const unsigned char* t = sqlite3_column_text(st_, col);
        return t ? std::string(reinterpret_cast<const char*>(t)) : std::string();
    }
    int int_(int col) const { return sqlite3_column_int(st_, col); }
    long long int64(int col) const { return sqlite3_column_int64(st_, col); }
    std::vector<uint8_t> blob(int col) const {
        const void* p = sqlite3_column_blob(st_, col);
        int n = sqlite3_column_bytes(st_, col);
        if (!p || n <= 0) return {};
        const uint8_t* b = reinterpret_cast<const uint8_t*>(p);
        return std::vector<uint8_t>(b, b + n);
    }

    sqlite3_stmt* raw() { return st_; }

private:
    sqlite3* db_;
    sqlite3_stmt* st_ = nullptr;
};

} // anonymous namespace

// ─────────────────────────────────────────────────────────────────────────
// Construction / schema
// ─────────────────────────────────────────────────────────────────────────
Database::Database(const std::string& path) : path_(path) {
    if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
        std::string msg = db_ ? sqlite3_errmsg(db_) : "unknown error";
        throw std::runtime_error("Cannot open database at " + path + ": " + msg);
    }

    networked_ = is_network_db_path(fs::path(path));
    if (networked_) {
        // Rollback journal (SQLite's default) instead of WAL: WAL requires
        // shared-memory locking primitives that most network filesystems
        // (SMB/CIFS — a mapped network drive) don't reliably support. Using
        // WAL over a network share risks spurious "database is locked"
        // errors under concurrent access from multiple machines, and in
        // the worst case, corruption. A longer busy-timeout absorbs the
        // extra latency and multi-user contention a network share adds.
        exec("PRAGMA journal_mode=DELETE;");
        sqlite3_busy_timeout(db_, 15000);
    } else {
        // A single machine's own local file: WAL is safe here and faster
        // for our read-heavy polling pattern.
        exec("PRAGMA journal_mode=WAL;");
        sqlite3_busy_timeout(db_, 5000);
    }
    exec("PRAGMA foreign_keys=OFF;");
    init_schema();
}

Database::~Database() {
    if (db_) sqlite3_close(db_);
}

void Database::exec(const std::string& sql) {
    char* err = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "unknown";
        sqlite3_free(err);
        // Column-already-exists / table-already-exists type errors are expected
        // during ALTER-TABLE migrations on an already-migrated DB — ignore those,
        // exactly like the Python code's `except Exception: pass`.
    }
}

void Database::init_schema() {
    std::lock_guard<std::mutex> lock(mtx_);
    exec(R"SQL(
    CREATE TABLE IF NOT EXISTS users (
        id INTEGER PRIMARY KEY,
        name TEXT UNIQUE NOT NULL,
        role TEXT NOT NULL,
        pw_hash TEXT NOT NULL
    );
    CREATE TABLE IF NOT EXISTS workplaces (
        id INTEGER PRIMARY KEY,
        name TEXT UNIQUE NOT NULL
    );
    CREATE TABLE IF NOT EXISTS tickets (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        title TEXT NOT NULL,
        description TEXT,
        status TEXT DEFAULT 'open',
        priority TEXT DEFAULT 'medium',
        created_by TEXT NOT NULL,
        assigned_to TEXT,
        workplace TEXT,
        slack_msg_id TEXT,
        created_at TEXT NOT NULL,
        updated_at TEXT NOT NULL,
        closed_at TEXT,
        resolution TEXT
    );
    CREATE TABLE IF NOT EXISTS ticket_logs (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        ticket_id INTEGER NOT NULL,
        action TEXT NOT NULL,
        user_name TEXT NOT NULL,
        timestamp TEXT NOT NULL,
        notes TEXT
    );
    CREATE TABLE IF NOT EXISTS daily_reports (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        user_name TEXT NOT NULL,
        report_date TEXT NOT NULL,
        content TEXT,
        created_at TEXT NOT NULL
    );
    CREATE TABLE IF NOT EXISTS notifications (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        to_user TEXT NOT NULL,
        message TEXT NOT NULL,
        created_at TEXT NOT NULL,
        read INTEGER DEFAULT 0
    );
    CREATE TABLE IF NOT EXISTS tasks (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        title TEXT NOT NULL,
        description TEXT,
        status TEXT DEFAULT 'pending',
        created_by TEXT NOT NULL,
        assigned_to TEXT,
        created_at TEXT NOT NULL,
        started_at TEXT,
        completed_at TEXT,
        notes TEXT
    );
    CREATE TABLE IF NOT EXISTS attachments (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        ticket_id INTEGER NOT NULL,
        filename TEXT NOT NULL,
        data BLOB NOT NULL,
        uploaded_by TEXT NOT NULL,
        uploaded_at TEXT NOT NULL
    );
    CREATE TABLE IF NOT EXISTS archived_tickets (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        original_id INTEGER,
        month TEXT,
        title TEXT NOT NULL,
        description TEXT,
        status TEXT,
        priority TEXT,
        created_by TEXT,
        assigned_to TEXT,
        workplace TEXT,
        slack_msg_id TEXT,
        created_at TEXT,
        closed_at TEXT,
        resolution TEXT,
        archived_at TEXT NOT NULL
    );
    CREATE INDEX IF NOT EXISTS idx_tickets_status      ON tickets(status);
    CREATE INDEX IF NOT EXISTS idx_tickets_assigned_to ON tickets(assigned_to);
    CREATE INDEX IF NOT EXISTS idx_ticket_logs_ticket   ON ticket_logs(ticket_id);
    CREATE INDEX IF NOT EXISTS idx_tasks_assigned_to    ON tasks(assigned_to);
    CREATE INDEX IF NOT EXISTS idx_notifications_touser ON notifications(to_user);
    )SQL");

    // Seed users
    for (auto& [name, info] : users_ordered()) {
        Stmt st(db_, "INSERT OR IGNORE INTO users(name,role,pw_hash) VALUES(?,?,?)");
        st.bind(1, name);
        st.bind(2, info.role);
        st.bind(3, util::hash_pw(default_passwords().at(name)));
        st.step();
    }
    // Seed workplaces
    for (auto& wp : {"Office A","Office B","Server Room","Remote","Reception","Lab",
                      "OP","AH","AC","SF","MN","LA","HR"}) {
        Stmt st(db_, "INSERT OR IGNORE INTO workplaces(name) VALUES(?)");
        st.bind(1, std::string(wp));
        st.step();
    }

    // Best-effort migrations for older schemas (same as Python's ALTER TABLE loop)
    for (auto& m : {
            "ALTER TABLE tickets ADD COLUMN slack_msg_id TEXT DEFAULT ''",
            "ALTER TABLE tickets ADD COLUMN closed_at TEXT",
            "ALTER TABLE tickets ADD COLUMN resolution TEXT",
            // updated_at was added after the original schema shipped; some
            // existing databases predate it entirely and are missing the
            // column (SQLite's CREATE TABLE IF NOT EXISTS won't add it to
            // an already-existing table), which breaks every INSERT that
            // supplies it — e.g. Slack sync creating a ticket.
            "ALTER TABLE tickets ADD COLUMN updated_at TEXT",
            "ALTER TABLE ticket_logs ADD COLUMN notes TEXT",
            "ALTER TABLE tasks ADD COLUMN started_at TEXT",
            "ALTER TABLE tasks ADD COLUMN completed_at TEXT",
            "ALTER TABLE notifications ADD COLUMN to_user TEXT NOT NULL DEFAULT ''",
            "ALTER TABLE notifications ADD COLUMN read INTEGER DEFAULT 0",
         }) {
        exec(m);
    }
    // Backfill updated_at for any rows left NULL by the ALTER TABLE above
    // (both newly-migrated old rows and any inserted before this fix).
    exec("UPDATE tickets SET updated_at = created_at WHERE updated_at IS NULL;");
}

// ─────────────────────────────────────────────────────────────────────────
// Auth
// ─────────────────────────────────────────────────────────────────────────
bool Database::check_login(const std::string& name, const std::string& pw) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT pw_hash FROM users WHERE name=?");
    st.bind(1, name);
    if (!st.step()) return false;
    return st.text(0) == util::hash_pw(pw);
}

void Database::change_password(const std::string& name, const std::string& new_pw) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "UPDATE users SET pw_hash=? WHERE name=?");
    st.bind(1, util::hash_pw(new_pw));
    st.bind(2, name);
    st.step();
}

// ─────────────────────────────────────────────────────────────────────────
// Tickets
// ─────────────────────────────────────────────────────────────────────────
static const char* TICKET_SELECT =
    "SELECT id, title, description, status, priority, "
    "created_by, COALESCE(assigned_to,''), COALESCE(workplace,''), "
    "COALESCE(slack_msg_id,''), created_at, created_at, "
    "COALESCE(closed_at,''), COALESCE(resolution,'') "
    "FROM tickets";

static Ticket row_to_ticket(Stmt& st) {
    Ticket t;
    t.id = st.int_(0);
    t.title = st.text(1);
    t.description = st.text(2);
    t.status = st.text(3);
    t.priority = st.text(4);
    t.created_by = st.text(5);
    t.assigned_to = st.text(6);
    t.workplace = st.text(7);
    t.slack_msg_id = st.text(8);
    t.created_at = st.text(9);
    t.updated_at = st.text(10);
    t.closed_at = st.text(11);
    t.resolution = st.text(12);
    return t;
}

std::vector<Ticket> Database::get_tickets(const std::string& status, const std::string& assigned_to) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string q = std::string(TICKET_SELECT) + " WHERE 1=1";
    if (!status.empty()) q += " AND status=?";
    if (!assigned_to.empty()) q += " AND assigned_to=?";
    q += " ORDER BY created_at DESC";
    Stmt st(db_, q);
    int idx = 1;
    if (!status.empty()) st.bind(idx++, status);
    if (!assigned_to.empty()) st.bind(idx++, assigned_to);
    std::vector<Ticket> out;
    while (st.step()) out.push_back(row_to_ticket(st));
    return out;
}

std::vector<Ticket> Database::get_tickets_for_user_on_date(const std::string& user, const std::string& ymd) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string q = std::string(TICKET_SELECT) +
        " WHERE (created_by=? OR assigned_to=?) AND DATE(created_at)=? ORDER BY created_at";
    Stmt st(db_, q);
    st.bind(1, user); st.bind(2, user); st.bind(3, ymd);
    std::vector<Ticket> out;
    while (st.step()) out.push_back(row_to_ticket(st));
    return out;
}

std::vector<Ticket> Database::get_tickets_in_month(const std::string& yyyymm) {
    // Mirrors Python: filters tickets client-side by created_at.startswith(month).
    auto all = get_tickets();
    std::vector<Ticket> out;
    for (auto& t : all)
        if (t.created_at.rfind(yyyymm, 0) == 0) out.push_back(t);
    return out;
}

bool Database::get_ticket(int id, Ticket& out) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, std::string(TICKET_SELECT) + " WHERE id=?");
    st.bind(1, id);
    if (!st.step()) return false;
    out = row_to_ticket(st);
    return true;
}

int Database::create_ticket(const std::string& title, const std::string& desc, const std::string& created_by,
                             const std::string& workplace, const std::string& priority,
                             const std::string& slack_msg_id, const std::string& assigned_to) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    int tid;
    {
        Stmt st(db_,
            "INSERT INTO tickets(title,description,status,priority,created_by,assigned_to,workplace,slack_msg_id,created_at,updated_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?)");
        st.bind(1, title);
        st.bind(2, desc);
        st.bind(3, std::string("open"));
        st.bind(4, priority);
        st.bind(5, created_by);
        st.bind_opt(6, assigned_to);
        st.bind(7, workplace);
        st.bind(8, slack_msg_id);
        st.bind(9, now);
        st.bind(10, now); // updated_at: schema declares this NOT NULL with no default;
                          // _ticket_select() aliases created_at AS updated_at everywhere anyway,
                          // so this column is otherwise unused — just keep it satisfied.
        st.step();
        tid = (int)sqlite3_last_insert_rowid(db_);
    }
    {
        Stmt st(db_, "INSERT INTO ticket_logs(ticket_id,action,user_name,timestamp,notes) VALUES(?,?,?,?,?)");
        st.bind(1, tid); st.bind(2, std::string("created")); st.bind(3, created_by);
        st.bind(4, now); st.bind(5, "Ticket created: " + title);
        st.step();
    }
    return tid;
}

void Database::assign_ticket(int ticket_id, const std::string& assigned_to, const std::string& by_user) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    {
        Stmt st(db_, "UPDATE tickets SET assigned_to=?,status='in_progress' WHERE id=?");
        st.bind(1, assigned_to); st.bind(2, ticket_id);
        st.step();
    }
    {
        Stmt st(db_, "INSERT INTO ticket_logs(ticket_id,action,user_name,timestamp,notes) VALUES(?,?,?,?,?)");
        st.bind(1, ticket_id); st.bind(2, std::string("assigned")); st.bind(3, by_user);
        st.bind(4, now); st.bind(5, "Assigned to " + assigned_to);
        st.step();
    }
    if (assigned_to != by_user) {
        Stmt st(db_, "INSERT INTO notifications(to_user,message,created_at) VALUES(?,?,?)");
        st.bind(1, assigned_to);
        st.bind(2, "[Ticket] " + by_user + " assigned you ticket #" + std::to_string(ticket_id));
        st.bind(3, now);
        st.step();
    }
}

void Database::close_ticket(int ticket_id, const std::string& by_user, const std::string& resolution) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    {
        Stmt st(db_, "UPDATE tickets SET status='closed',closed_at=?,resolution=? WHERE id=?");
        st.bind(1, now); st.bind(2, resolution); st.bind(3, ticket_id);
        st.step();
    }
    Stmt st(db_, "INSERT INTO ticket_logs(ticket_id,action,user_name,timestamp,notes) VALUES(?,?,?,?,?)");
    st.bind(1, ticket_id); st.bind(2, std::string("closed")); st.bind(3, by_user);
    st.bind(4, now); st.bind(5, "Resolution: " + resolution);
    st.step();
}

void Database::update_ticket(int ticket_id, const std::string& title, const std::string& description,
                              const std::string& by_user) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    {
        Stmt st(db_, "UPDATE tickets SET title=?, description=? WHERE id=?");
        st.bind(1, title); st.bind(2, description); st.bind(3, ticket_id);
        st.step();
    }
    Stmt st(db_, "INSERT INTO ticket_logs(ticket_id,action,user_name,timestamp,notes) VALUES(?,?,?,?,?)");
    st.bind(1, ticket_id); st.bind(2, std::string("edited")); st.bind(3, by_user);
    st.bind(4, now); st.bind(5, std::string("Title/description updated"));
    st.step();
}

void Database::reassign_ticket_any(int ticket_id, const std::string& assigned_to, const std::string& by_user) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    {
        Stmt st(db_, "UPDATE tickets SET assigned_to=? WHERE id=?");
        st.bind(1, assigned_to); st.bind(2, ticket_id);
        st.step();
    }
    {
        Stmt st(db_, "INSERT INTO ticket_logs(ticket_id,action,user_name,timestamp,notes) VALUES(?,?,?,?,?)");
        st.bind(1, ticket_id); st.bind(2, std::string("reassigned")); st.bind(3, by_user);
        st.bind(4, now); st.bind(5, "Reassigned to " + assigned_to);
        st.step();
    }
    if (assigned_to != by_user) {
        Stmt st(db_, "INSERT INTO notifications(to_user,message,created_at) VALUES(?,?,?)");
        st.bind(1, assigned_to);
        st.bind(2, "[Ticket] " + by_user + " reassigned ticket #" + std::to_string(ticket_id) + " to you");
        st.bind(3, now);
        st.step();
    }
}

void Database::set_workplace_if_missing(int ticket_id, const std::string& workplace) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "UPDATE tickets SET workplace=? WHERE id=? AND (workplace IS NULL OR workplace='')");
    st.bind(1, workplace); st.bind(2, ticket_id);
    st.step();
}

std::vector<TicketLog> Database::get_logs(int ticket_id) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string q = "SELECT id,ticket_id,action,user_name,timestamp,notes FROM ticket_logs";
    if (ticket_id != 0) q += " WHERE ticket_id=?";
    q += " ORDER BY id DESC";
    Stmt st(db_, q);
    if (ticket_id != 0) st.bind(1, ticket_id);
    std::vector<TicketLog> out;
    while (st.step()) {
        TicketLog l;
        l.id = st.int_(0); l.ticket_id = st.int_(1);
        l.action = st.text(2); l.user_name = st.text(3);
        l.timestamp = st.text(4); l.notes = st.text(5);
        out.push_back(l);
    }
    return out;
}

// ─────────────────────────────────────────────────────────────────────────
// Daily reports
// ─────────────────────────────────────────────────────────────────────────
void Database::save_daily_report(const std::string& user_name, const std::string& content) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    std::string today = util::today_date();
    {
        Stmt st(db_, "DELETE FROM daily_reports WHERE user_name=? AND report_date=?");
        st.bind(1, user_name); st.bind(2, today);
        st.step();
    }
    Stmt st(db_, "INSERT INTO daily_reports(user_name,report_date,content,created_at) VALUES(?,?,?,?)");
    st.bind(1, user_name); st.bind(2, today); st.bind(3, content); st.bind(4, now);
    st.step();
}

std::vector<DailyReportRow> Database::get_daily_reports(const std::string& start, const std::string& end,
                                                          const std::string& user) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string q = "SELECT id,user_name,report_date,content,created_at FROM daily_reports WHERE 1=1";
    if (!start.empty()) q += " AND report_date>=?";
    if (!end.empty())   q += " AND report_date<=?";
    if (!user.empty())  q += " AND user_name=?";
    q += " ORDER BY report_date DESC, user_name";
    Stmt st(db_, q);
    int idx = 1;
    if (!start.empty()) st.bind(idx++, start);
    if (!end.empty())   st.bind(idx++, end);
    if (!user.empty())  st.bind(idx++, user);
    std::vector<DailyReportRow> out;
    while (st.step()) {
        DailyReportRow r;
        r.id = st.int_(0); r.user_name = st.text(1); r.report_date = st.text(2);
        r.content = st.text(3); r.created_at = st.text(4);
        out.push_back(r);
    }
    return out;
}

// ─────────────────────────────────────────────────────────────────────────
// Notifications
// ─────────────────────────────────────────────────────────────────────────
std::vector<NotificationRow> Database::get_unread_notifications(const std::string& user) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT id,to_user,message,created_at,read FROM notifications WHERE to_user=? AND read=0 ORDER BY created_at DESC");
    st.bind(1, user);
    std::vector<NotificationRow> out;
    while (st.step()) {
        NotificationRow n;
        n.id = st.int_(0); n.to_user = st.text(1); n.message = st.text(2);
        n.created_at = st.text(3); n.read = st.int_(4);
        out.push_back(n);
    }
    return out;
}

void Database::mark_notifications_read(const std::string& user) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "UPDATE notifications SET read=1 WHERE to_user=?");
    st.bind(1, user);
    st.step();
}

void Database::add_notification(const std::string& to_user, const std::string& message) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "INSERT INTO notifications(to_user,message,created_at) VALUES(?,?,?)");
    st.bind(1, to_user); st.bind(2, message); st.bind(3, util::now_iso());
    st.step();
}

long long Database::max_notification_id_for(const std::string& user) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT MAX(id) FROM notifications WHERE to_user=?");
    st.bind(1, user);
    if (st.step()) return st.int64(0);
    return 0;
}

// ─────────────────────────────────────────────────────────────────────────
// Stats / workplaces
// ─────────────────────────────────────────────────────────────────────────
StatsResult Database::get_stats(const std::string& month) {
    std::lock_guard<std::mutex> lock(mtx_);
    StatsResult r;
    std::string base = month.empty() ? "" : "WHERE created_at LIKE ?";
    {
        Stmt st(db_, "SELECT COUNT(*) FROM tickets " + base);
        if (!month.empty()) st.bind(1, month + "%");
        if (st.step()) r.total = st.int_(0);
    }
    {
        std::string q = "SELECT COUNT(*) FROM tickets " + base + (base.empty() ? "WHERE status='closed'" : " AND status='closed'");
        Stmt st(db_, q);
        if (!month.empty()) st.bind(1, month + "%");
        if (st.step()) r.closed = st.int_(0);
    }
    {
        Stmt st(db_, "SELECT COALESCE(assigned_to,''), COUNT(*) FROM tickets " + base + " GROUP BY assigned_to");
        if (!month.empty()) st.bind(1, month + "%");
        while (st.step()) r.by_user.push_back({st.text(0), st.int_(1)});
    }
    {
        Stmt st(db_, "SELECT COALESCE(workplace,''), COUNT(*) FROM tickets " + base + " GROUP BY workplace");
        if (!month.empty()) st.bind(1, month + "%");
        while (st.step()) r.by_workplace.push_back({st.text(0), st.int_(1)});
    }
    return r;
}

std::vector<std::string> Database::get_workplaces() {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT name FROM workplaces ORDER BY name");
    std::vector<std::string> out;
    while (st.step()) out.push_back(st.text(0));
    return out;
}

// ─────────────────────────────────────────────────────────────────────────
// Attachments
// ─────────────────────────────────────────────────────────────────────────
void Database::add_attachment(int ticket_id, const std::string& filename, const std::vector<uint8_t>& data,
                               const std::string& uploaded_by) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "INSERT INTO attachments(ticket_id,filename,data,uploaded_by,uploaded_at) VALUES(?,?,?,?,?)");
    st.bind(1, ticket_id); st.bind(2, filename); st.bind(3, data);
    st.bind(4, uploaded_by); st.bind(5, util::now_iso());
    st.step();
}

std::vector<AttachmentRow> Database::get_attachments(int ticket_id) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT id,filename,data,uploaded_by,uploaded_at FROM attachments WHERE ticket_id=? ORDER BY uploaded_at");
    st.bind(1, ticket_id);
    std::vector<AttachmentRow> out;
    while (st.step()) {
        AttachmentRow a;
        a.id = st.int_(0); a.filename = st.text(1); a.data = st.blob(2);
        a.uploaded_by = st.text(3); a.uploaded_at = st.text(4);
        out.push_back(a);
    }
    return out;
}

bool Database::has_attachments(int ticket_id) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT COUNT(*) FROM attachments WHERE ticket_id=?");
    st.bind(1, ticket_id);
    return st.step() && st.int_(0) > 0;
}

bool Database::ticket_exists_for_slack(const std::string& slack_ts) {
    if (slack_ts.empty()) return false;
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT COUNT(*) FROM tickets WHERE slack_msg_id=?");
    st.bind(1, slack_ts);
    return st.step() && st.int_(0) > 0;
}

std::string Database::highest_slack_ts() {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT slack_msg_id FROM tickets WHERE slack_msg_id != '' ORDER BY slack_msg_id DESC LIMIT 1");
    if (st.step()) return st.text(0);
    return "0";
}

// ─────────────────────────────────────────────────────────────────────────
// Tasks
// ─────────────────────────────────────────────────────────────────────────
static TaskItem row_to_task(Stmt& st) {
    TaskItem t;
    t.id = st.int_(0); t.title = st.text(1); t.description = st.text(2);
    t.status = st.text(3); t.created_by = st.text(4); t.assigned_to = st.text(5);
    t.created_at = st.text(6); t.started_at = st.text(7); t.completed_at = st.text(8);
    t.notes = st.text(9);
    return t;
}

int Database::create_task(const std::string& title, const std::string& desc, const std::string& created_by,
                           const std::string& assigned_to, const std::string& notes) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    int tid;
    {
        Stmt st(db_,
            "INSERT INTO tasks(title,description,status,created_by,assigned_to,created_at,notes) "
            "VALUES(?,?,?,?,?,?,?)");
        st.bind(1, title); st.bind(2, desc); st.bind(3, std::string("pending"));
        st.bind(4, created_by); st.bind_opt(5, assigned_to); st.bind(6, now); st.bind(7, notes);
        st.step();
        tid = (int)sqlite3_last_insert_rowid(db_);
    }
    if (!assigned_to.empty() && assigned_to != created_by) {
        Stmt st(db_, "INSERT INTO notifications(to_user,message,created_at) VALUES(?,?,?)");
        st.bind(1, assigned_to);
        st.bind(2, "[Task] " + created_by + " assigned you a task: " + title);
        st.bind(3, now);
        st.step();
    }
    return tid;
}

std::vector<TaskItem> Database::get_tasks(const std::string& status, const std::string& assigned_to) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string q = "SELECT id,title,description,status,created_by,COALESCE(assigned_to,''),created_at,"
                     "COALESCE(started_at,''),COALESCE(completed_at,''),COALESCE(notes,'') FROM tasks WHERE 1=1";
    if (!status.empty()) q += " AND status=?";
    if (!assigned_to.empty()) q += " AND assigned_to=?";
    q += " ORDER BY created_at DESC";
    Stmt st(db_, q);
    int idx = 1;
    if (!status.empty()) st.bind(idx++, status);
    if (!assigned_to.empty()) st.bind(idx++, assigned_to);
    std::vector<TaskItem> out;
    while (st.step()) out.push_back(row_to_task(st));
    return out;
}

bool Database::get_task(int id, TaskItem& out) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "SELECT id,title,description,status,created_by,COALESCE(assigned_to,''),created_at,"
                 "COALESCE(started_at,''),COALESCE(completed_at,''),COALESCE(notes,'') FROM tasks WHERE id=?");
    st.bind(1, id);
    if (!st.step()) return false;
    out = row_to_task(st);
    return true;
}

void Database::start_task(int task_id, const std::string& /*by_user*/) {
    std::lock_guard<std::mutex> lock(mtx_);
    Stmt st(db_, "UPDATE tasks SET status='in_progress', started_at=? WHERE id=?");
    st.bind(1, util::now_iso()); st.bind(2, task_id);
    st.step();
}

void Database::complete_task(int task_id, const std::string& by_user, const std::string& notes) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    std::string created_by, title;
    {
        Stmt st(db_, "UPDATE tasks SET status='done', completed_at=?, notes=? WHERE id=?");
        st.bind(1, now); st.bind(2, notes); st.bind(3, task_id);
        st.step();
    }
    {
        Stmt st(db_, "SELECT created_by, title FROM tasks WHERE id=?");
        st.bind(1, task_id);
        if (st.step()) { created_by = st.text(0); title = st.text(1); }
    }
    if (!created_by.empty() && created_by != by_user) {
        Stmt st(db_, "INSERT INTO notifications(to_user,message,created_at) VALUES(?,?,?)");
        st.bind(1, created_by);
        st.bind(2, "[Done] " + by_user + " completed task: " + title);
        st.bind(3, now);
        st.step();
    }
}

void Database::assign_task(int task_id, const std::string& assigned_to, const std::string& by_user) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    {
        Stmt st(db_, "UPDATE tasks SET assigned_to=? WHERE id=?");
        st.bind(1, assigned_to); st.bind(2, task_id);
        st.step();
    }
    if (assigned_to != by_user) {
        std::string title = "#" + std::to_string(task_id);
        {
            Stmt st(db_, "SELECT title FROM tasks WHERE id=?");
            st.bind(1, task_id);
            if (st.step()) title = st.text(0);
        }
        Stmt st(db_, "INSERT INTO notifications(to_user,message,created_at) VALUES(?,?,?)");
        st.bind(1, assigned_to);
        st.bind(2, "[Task] " + by_user + " assigned you task: " + title);
        st.bind(3, now);
        st.step();
    }
}

// ─────────────────────────────────────────────────────────────────────────
// Maintenance
// ─────────────────────────────────────────────────────────────────────────
void Database::archive_all_tickets() {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string now = util::now_iso();
    std::string month = util::current_month();

    std::vector<std::array<std::string, 12>> rows; // matches original SELECT column list below
    {
        Stmt st(db_,
            "SELECT id,title,description,status,priority,created_by,assigned_to,"
            "workplace,slack_msg_id,created_at,closed_at,resolution FROM tickets");
        while (st.step()) {
            rows.push_back({
                st.text(0), st.text(1), st.text(2), st.text(3), st.text(4), st.text(5),
                st.text(6), st.text(7), st.text(8), st.text(9), st.text(10), st.text(11)
            });
        }
    }
    for (auto& r : rows) {
        Stmt st(db_,
            "INSERT INTO archived_tickets"
            "(original_id,month,title,description,status,priority,created_by,"
            "assigned_to,workplace,slack_msg_id,created_at,closed_at,resolution,archived_at)"
            " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        st.bind(1, std::atoi(r[0].c_str()));
        st.bind(2, month);
        st.bind(3, r[1]); st.bind(4, r[2]); st.bind(5, r[3]); st.bind(6, r[4]);
        st.bind(7, r[5]); st.bind(8, r[6]); st.bind(9, r[7]); st.bind(10, r[8]);
        st.bind(11, r[9]); st.bind(12, r[10]); st.bind(13, r[11]);
        st.bind(14, now);
        st.step();
    }
    exec("DELETE FROM ticket_logs;");
    exec("DELETE FROM tickets;");
    exec("DELETE FROM notifications;");
}

void Database::clean_history(const std::string& mode, int days) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (mode == "closed_old") {
        std::time_t t = std::time(nullptr) - (long long)days * 86400;
        std::tm tmv{};
#if defined(_WIN32)
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        std::ostringstream os;
        os << std::put_time(&tmv, "%Y-%m-%dT%H:%M:%S");
        std::string cutoff = os.str();
        {
            Stmt st(db_, "DELETE FROM ticket_logs WHERE ticket_id IN "
                         "(SELECT id FROM tickets WHERE status='closed' AND closed_at<?)");
            st.bind(1, cutoff);
            st.step();
        }
        Stmt st(db_, "DELETE FROM tickets WHERE status='closed' AND closed_at<?");
        st.bind(1, cutoff);
        st.step();
    } else if (mode == "all_closed") {
        exec("DELETE FROM ticket_logs WHERE ticket_id IN (SELECT id FROM tickets WHERE status='closed');");
        exec("DELETE FROM tickets WHERE status='closed';");
    } else if (mode == "all") {
        exec("DELETE FROM ticket_logs;");
        exec("DELETE FROM tickets;");
        exec("DELETE FROM notifications;");
    }
}

} // namespace app
