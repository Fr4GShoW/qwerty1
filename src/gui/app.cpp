#include "gui/app.hpp"
#include "gui/theme.hpp"
#include "util.hpp"
#include "config.hpp"
#include "common.hpp"
#include "platform.hpp"
#include "pdf_writer.hpp"
#include "imgui.h"
#include <tinyfiledialogs.h>
#include <chrono>
#include <algorithm>
#include <cstring>
#include <sstream>
#include <iostream>
#include <fstream>

namespace app::gui {

// ─────────────────────────────────────────────────────────────────────────
// small local helpers
// ─────────────────────────────────────────────────────────────────────────
namespace {
std::vector<std::string> all_user_names() {
    std::vector<std::string> v;
    for (auto& [n, _] : users_ordered()) v.push_back(n);
    return v;
}
std::vector<std::string> other_user_names(const std::string& me) {
    std::vector<std::string> v;
    for (auto& n : all_user_names()) if (n != me) v.push_back(n);
    return v;
}
void set_buf(std::vector<char>& buf, const std::string& s) {
    std::fill(buf.begin(), buf.end(), 0);
    size_t n = std::min(buf.size() - 1, s.size());
    std::memcpy(buf.data(), s.data(), n);
}
std::string buf_str(const std::vector<char>& buf) {
    return std::string(buf.data());
}
const char* nz(const std::string& s) { return s.empty() ? "-" : s.c_str(); }
} // anonymous namespace

// ─────────────────────────────────────────────────────────────────────────
// construction / teardown
// ─────────────────────────────────────────────────────────────────────────
App::App() {
    db_ = std::make_unique<Database>(db_path().string());
    config_ = load_config();

    pw_buf_.assign(128, 0);
    edit_title_buf_.assign(512, 0);
    edit_desc_buf_.assign(8192, 0);
    close_problem_buf_.assign(4096, 0);
    close_resolution_buf_.assign(4096, 0);
    task_complete_notes_buf_.assign(2048, 0);
    batch_close_problem_buf_.assign(4096, 0);
    batch_close_resolution_buf_.assign(4096, 0);
    nt_title_.assign(512, 0);
    nt_desc_.assign(8192, 0);
    nt_workplace_.assign(128, 0);
    ntk_title_.assign(512, 0);
    ntk_desc_.assign(4096, 0);
    ntk_notes_.assign(2048, 0);
    daily_report_buf_.assign(8192, 0);
    old_pw_buf_.assign(128, 0);
    new_pw_buf_.assign(128, 0);
    new_pw2_buf_.assign(128, 0);
    for (size_t i = 0; i < users_ordered().size(); ++i) {
        std::vector<char> b(128, 0);
        win_map_entries_.push_back(std::move(b));
    }
    // Pre-fill Windows-username mapping fields from config, if present.
    auto mapping = config_.value("win_user_map", nlohmann::json::object());
    size_t idx = 0;
    for (auto& [uname, info] : users_ordered()) {
        for (auto it = mapping.begin(); it != mapping.end(); ++it) {
            if (it.value().is_string() && it.value().get<std::string>() == uname) {
                set_buf(win_map_entries_[idx], it.key());
                break;
            }
        }
        ++idx;
    }

    // Validate config.json up front (win_user_map targets, Slack token shape).
    // This is offline/format-only — no network call happens here.
    config_warnings_ = validate_config(config_);

    // Live Slack token check happens on a background thread so a slow or
    // unreachable network never blocks the UI from appearing.
    kick_off_slack_auth_check();

    try_autologin();
}

App::~App() {
    stop_background_workers();
}

std::string App::get_current_user() {
    std::lock_guard<std::mutex> lock(user_mtx_);
    return current_user_;
}
void App::set_current_user(const std::string& u) {
    std::lock_guard<std::mutex> lock(user_mtx_);
    current_user_ = u;
}

// ─────────────────────────────────────────────────────────────────────────
// login / logout
// ─────────────────────────────────────────────────────────────────────────
void App::try_autologin() {
    // Mirrors Python's Windows-login-username auto-detection (_WIN_USER_MAP),
    // extended with any custom mapping saved in Settings.
    std::string os_user = util::to_lower(platform::current_os_username());
    if (os_user.empty()) return;

    auto mapping = config_.value("win_user_map", nlohmann::json::object());
    for (auto it = mapping.begin(); it != mapping.end(); ++it) {
        if (!it.value().is_string()) continue;
        std::string frag = util::to_lower(it.key());
        std::string appuser = it.value().get<std::string>();
        if (!frag.empty() && os_user.find(frag) != std::string::npos && find_user(appuser)) {
            do_login(appuser);
            return;
        }
    }
    for (auto& [frag, appuser] : win_user_map_defaults()) {
        if (os_user.find(frag) != std::string::npos && find_user(appuser)) {
            do_login(appuser);
            return;
        }
    }
}

void App::do_login(const std::string& user) {
    set_current_user(user);
    notif_startup_id_ = db_->max_notification_id_for(user);
    screen_ = Screen::Dashboard;
    start_background_workers();
}

void App::do_logout() {
    stop_background_workers();
    set_current_user("");
    screen_ = Screen::Login;
    login_error_.clear();
    std::fill(pw_buf_.begin(), pw_buf_.end(), 0);
}

// ─────────────────────────────────────────────────────────────────────────
// background workers (mirrors Python's self.after()-based poll loops)
// ─────────────────────────────────────────────────────────────────────────
void App::start_background_workers() {
    running_ = true;

    notif_thread_ = std::thread([this]() {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        while (running_) {
            std::string user = get_current_user();
            if (!user.empty()) {
                try {
                    auto notifs = db_->get_unread_notifications(user);
                    std::vector<NotificationRow> fresh;
                    for (auto& n : notifs) if ((long long)n.id > notif_startup_id_) fresh.push_back(n);
                    if (!fresh.empty()) {
                        std::lock_guard<std::mutex> lock(popup_mtx_);
                        for (auto& n : fresh) {
                            popup_queue_.push_back(n.message);
                            if ((long long)n.id > notif_startup_id_) notif_startup_id_ = n.id;
                        }
                        db_->mark_notifications_read(user);
                    } else if (!notifs.empty()) {
                        db_->mark_notifications_read(user);
                    }
                } catch (...) {}
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15000));
        }
    });

    slack_poll_thread_ = std::thread([this]() {
        while (running_) {
            std::string user = get_current_user();
            if (!user.empty()) {
                std::string result;
                int created_this_pass = 0;
                try {
                    auto msgs = slack_client.get_messages(50);

                    // get_messages() reports failures as a single synthetic
                    // message with user set to one of these — check that
                    // FIRST so a persistent API/connection error shows up as
                    // an actual error in the sync log, not silently as
                    // "0 new tickets" (which looks identical to "nothing new
                    // happened in Slack," a completely different situation).
                    if (msgs.size() == 1 &&
                        (msgs[0].user == "Slack" || msgs[0].user == "Slack Error" || msgs[0].user == "Error")) {
                        result = "ERROR: " + msgs[0].text;
                    } else {
                        for (auto& m : msgs) {
                            if (m.text.empty() || m.ts == "0") continue;
                            if (m.user == "Slack" || m.user == "Slack Error" || m.user == "Error" || m.user == "Bot/System") continue;
                            if (db_->ticket_exists_for_slack(m.ts)) continue;

                            std::string title = m.text.substr(0, std::min<size_t>(80, m.text.size()));
                            std::string wp = util::detect_workplace_from_title(title);
                            if (wp.empty()) {
                                // Best-effort scan of the full text for a workplace code (e.g. "OP1-4").
                                for (auto& pfx : workplace_prefixes()) {
                                    auto pos = m.text.find(pfx);
                                    if (pos != std::string::npos) {
                                        std::string cand = m.text.substr(pos);
                                        std::string detected = util::detect_workplace_from_title(cand);
                                        if (!detected.empty()) { wp = detected; break; }
                                    }
                                }
                            }
                            int tid = db_->create_ticket(title, m.text, user, wp, "medium", m.ts, "");
                            created_this_pass++;
                            for (auto& f : m.files) {
                                try {
                                    auto data = slack_client.download_file(f.url);
                                    if (!data.empty()) db_->add_attachment(tid, f.name, data, user);
                                } catch (...) {}
                            }
                            platform::show_toast("TicketApp - New ticket #" + std::to_string(tid),
                                                  "From Slack: " + m.text.substr(0, std::min<size_t>(100, m.text.size())));
                            std::string short_text = m.text.substr(0, std::min<size_t>(60, m.text.size()));
                            for (auto& n : all_user_names())
                                if (n != user)
                                    db_->add_notification(n, "[Slack] New ticket: " + short_text);
                        }
                        result = created_this_pass > 0
                            ? ("OK: " + std::to_string(created_this_pass) + " new ticket(s) from " +
                               std::to_string(msgs.size()) + " message(s) fetched")
                            : ("OK: 0 new tickets (" + std::to_string(msgs.size()) + " message(s) fetched, none new)");
                    }
                } catch (const std::exception& e) {
                    result = std::string("EXCEPTION: ") + e.what();
                } catch (...) {
                    result = "EXCEPTION: unknown error";
                }
                {
                    std::lock_guard<std::mutex> lock(slack_sync_log_mtx_);
                    slack_sync_last_result_ = result;
                    slack_sync_last_time_ = util::now_iso().substr(11, 8); // HH:MM:SS
                    slack_sync_tickets_created_ += created_this_pass;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(30000));
        }
    });

    autosave_thread_ = std::thread([this]() {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        while (running_) {
            std::string user = get_current_user();
            if (!user.empty()) {
                try {
                    std::string today = util::today_date();
                    auto existing = db_->get_daily_reports(today, today, user);
                    if (existing.empty()) {
                        auto tickets = db_->get_tickets_for_user_on_date(user, today);
                        if (!tickets.empty()) {
                            std::ostringstream os;
                            os << "Daily Report - " << user << " - " << today << "\n\n";
                            for (auto& t : tickets) {
                                std::string icon = t.status == "open" ? "[OPEN]" :
                                                    t.status == "in_progress" ? "[IN PROGRESS]" :
                                                    t.status == "closed" ? "[CLOSED]" : "";
                                os << "  #" << t.id << " " << icon << "  " << t.title << "\n";
                                if (!t.resolution.empty()) os << "    Resolution: " << t.resolution << "\n";
                            }
                            os << "\nAuto-saved by system.";
                            db_->save_daily_report(user, os.str());
                        }
                    }
                } catch (...) {}
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(3600000));
        }
    });
}

void App::stop_background_workers() {
    running_ = false;
    if (notif_thread_.joinable()) notif_thread_.detach();
    if (slack_poll_thread_.joinable()) slack_poll_thread_.detach();
    if (autosave_thread_.joinable()) autosave_thread_.detach();
    // detach rather than join: these loops sleep up to an hour, and this app
    // is short-lived per-session; detaching avoids blocking shutdown/logout.
}

void App::switch_screen(Screen s) {
    screen_ = s;
    detail_ticket_id_ = 0;
    detail_task_id_ = 0;
    batch_selected_ids_.clear();
}

// ─────────────────────────────────────────────────────────────────────────
// top-level render
// ─────────────────────────────────────────────────────────────────────────
void App::render() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("##root", nullptr, flags);

    if (get_current_user().empty()) {
        render_login();
    } else {
        render_sidebar();
        ImGui::SameLine();
        ImGui::BeginChild("##content", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
        switch (screen_) {
            case Screen::Dashboard:     render_dashboard(); break;
            case Screen::Slack:         render_slack(); break;
            case Screen::Tickets:       render_tickets(); break;
            case Screen::NewTicket:     render_new_ticket(); break;
            case Screen::Tasks:         render_tasks(); break;
            case Screen::NewTask:       render_new_task(); break;
            case Screen::Stats:         render_stats(); break;
            case Screen::DailyReport:   render_daily_report(); break;
            case Screen::MonthlyReport: render_monthly_report(); break;
            case Screen::Settings:      render_settings(); break;
            default: break;
        }
        ImGui::EndChild();
        render_ticket_detail_modal();
        render_task_detail_modal();
        render_notifications_popup();
    }
    ImGui::End();
}

// ─────────────────────────────────────────────────────────────────────────
// LOGIN
// ─────────────────────────────────────────────────────────────────────────
void App::render_login() {
    ImVec2 avail = ImGui::GetContentRegionAvail();
    ImGui::SetCursorPos(ImVec2(avail.x / 2 - 150, avail.y / 2 - 140));
    ImGui::BeginChild("##login_box", ImVec2(300, 280), false);

    ImGui::PushFont(nullptr);
    ImGui::TextColored(hex_to_imvec4("#60A5FA"), "IT Ticket System");
    ImGui::PopFont();
    ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "Nova Lines");
    ImGui::Spacing(); ImGui::Spacing();
    ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "Select your account:");

    auto names = all_user_names();
    if (login_user_index_ >= (int)names.size()) login_user_index_ = 0;
    ImGui::SetNextItemWidth(280);
    if (ImGui::BeginCombo("##user", names.empty() ? "" : names[login_user_index_].c_str())) {
        for (int i = 0; i < (int)names.size(); ++i) {
            bool sel = (i == login_user_index_);
            if (ImGui::Selectable(names[i].c_str(), sel)) login_user_index_ = i;
        }
        ImGui::EndCombo();
    }

    ImGui::SetNextItemWidth(280);
    bool enter = ImGui::InputText("##pw", pw_buf_.data(), pw_buf_.size(),
                                   ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::TextDisabled("Password");

    if (!login_error_.empty())
        ImGui::TextColored(hex_to_imvec4("#EF4444"), "%s", login_error_.c_str());

    bool clicked = ImGui::Button("Login", ImVec2(280, 38));
    if ((clicked || enter) && !names.empty()) {
        std::string uname = names[login_user_index_];
        if (db_->check_login(uname, buf_str(pw_buf_))) {
            login_error_.clear();
            do_login(uname);
        } else {
            login_error_ = "Wrong password";
        }
    }
    ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────
// SIDEBAR
// ─────────────────────────────────────────────────────────────────────────
void App::render_sidebar() {
    std::string user = get_current_user();
    const UserInfo* info = find_user(user);

    ImGui::BeginChild("##sidebar", ImVec2(220, 0), true);
    ImGui::Spacing();
    ImGui::TextColored(hex_to_imvec4("#60A5FA"), "IT Tickets");
    if (info) {
        ImGui::TextColored(hex_to_imvec4(info->color.c_str()), "%s", user.c_str());
        ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "%s", info->role == "leader" ? "Team Leader" : "IT Support");
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    struct NavItem { const char* label; Screen s; };
    static const NavItem items[] = {
        {"Dashboard",      Screen::Dashboard},
        {"Slack Channel",  Screen::Slack},
        {"All Tickets",    Screen::Tickets},
        {"New Ticket",     Screen::NewTicket},
        {"Tasks",          Screen::Tasks},
        {"Statistics",     Screen::Stats},
        {"Daily Report",   Screen::DailyReport},
        {"Monthly Report", Screen::MonthlyReport},
        {"Settings",       Screen::Settings},
    };
    for (auto& it : items) {
        bool active = (screen_ == it.s);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#2563EB"));
        if (ImGui::Button(it.label, ImVec2(-1, 34))) {
            switch_screen(it.s);
            if (it.s == Screen::NewTicket) {
                std::fill(nt_title_.begin(), nt_title_.end(), 0);
                std::fill(nt_desc_.begin(), nt_desc_.end(), 0);
                std::fill(nt_workplace_.begin(), nt_workplace_.end(), 0);
                nt_priority_index_ = 1; nt_assign_index_ = 0;
            }
            if (it.s == Screen::NewTask) {
                std::fill(ntk_title_.begin(), ntk_title_.end(), 0);
                std::fill(ntk_desc_.begin(), ntk_desc_.end(), 0);
                std::fill(ntk_notes_.begin(), ntk_notes_.end(), 0);
            }
            if (it.s == Screen::Slack) kick_off_slack_fetch();
        }
        if (active) ImGui::PopStyleColor();
    }

    // notification badge
    long long unread = 0;
    try { unread = (long long)db_->get_unread_notifications(user).size(); } catch (...) {}
    if (unread > 0) {
        ImGui::Spacing();
        ImGui::TextColored(hex_to_imvec4("#FCA5A5"), "%lld new", unread);
    }

    // ── sync status: shared (network) vs local-only, and how fresh the
    // data on screen actually is. Colors escalate the longer it's been,
    // since a long gap after a screen visit usually means the network
    // share dropped rather than nothing having changed.
    ImGui::Spacing();
    bool shared = db_ && db_->is_networked();
    ImGui::TextColored(hex_to_imvec4(shared ? "#22C55E" : "#F59E0B"),
                        "%s", shared ? "Shared (network)" : "Local only");
    double now_sb = ImGui::GetTime();
    if (last_sync_time_ > -1e8) {
        double age = now_sb - last_sync_time_;
        const char* color = age < 30.0 ? "#6B7280" : age < 120.0 ? "#F59E0B" : "#EF4444";
        if (age < 60.0)
            ImGui::TextColored(hex_to_imvec4(color), "Synced %ds ago", (int)age);
        else
            ImGui::TextColored(hex_to_imvec4(color), "Synced %dm ago", (int)(age / 60.0));
    } else {
        ImGui::TextColored(hex_to_imvec4("#6B7280"), "Not synced yet");
    }

    ImGui::Dummy(ImVec2(0, 10));
    ImVec2 remain = ImGui::GetContentRegionAvail();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + remain.y - 44);
    ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#7F1D1D"));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hex_to_imvec4("#991B1B"));
    if (ImGui::Button("Logout", ImVec2(-1, 34))) do_logout();
    ImGui::PopStyleColor(2);

    ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────
// DASHBOARD
// ─────────────────────────────────────────────────────────────────────────
void App::render_dashboard() {
    std::string user = get_current_user();
    double now = ImGui::GetTime();
    if (now - last_dashboard_refresh_ > 15.0) {
        cached_dashboard_tickets_ = db_->get_tickets("", user);   // ALL tickets assigned to me, any status
        cached_dashboard_tasks_ = db_->get_tasks("", user);       // ALL tasks assigned to me, any status
        cached_activity_ = db_->get_logs();
        last_dashboard_refresh_ = now; last_sync_time_ = now;
    }

    ImGui::Dummy(ImVec2(0, 6));
    ImGui::Text("Dashboard");
    ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "Welcome, %s  \xC2\xB7  %s",
                        user.c_str(), util::today_long().c_str());
    ImGui::Spacing();

    auto stats = db_->get_stats();
    struct Card { const char* label; int val; const char* color; };
    Card cards[] = {
        {"Total Tickets", stats.total, "#3B82F6"},
        {"Closed", stats.closed, "#22C55E"},
        {"Open", stats.total - stats.closed, "#EF4444"},
        {"My Tasks", (int)cached_dashboard_tasks_.size(), "#8B5CF6"},
    };
    for (auto& c : cards) {
        ImGui::BeginChild(c.label, ImVec2(160, 90), true);
        ImGui::PushStyleColor(ImGuiCol_Text, hex_to_imvec4(c.color));
        ImGui::SetCursorPosY(24);
        ImGui::SetCursorPosX((160 - ImGui::CalcTextSize(std::to_string(c.val).c_str()).x) / 2);
        ImGui::Text("%d", c.val);
        ImGui::PopStyleColor();
        ImGui::SetCursorPosX((160 - ImGui::CalcTextSize(c.label).x) / 2);
        ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "%s", c.label);
        ImGui::EndChild();
        ImGui::SameLine();
    }
    ImGui::NewLine();
    ImGui::Spacing();

    ImGui::Text("My Open Tickets");
    ticket_table("##dash_tickets", cached_dashboard_tickets_);

    ImGui::Spacing();
    ImGui::Text("My Pending Tasks");
    std::vector<TaskItem> my_pending;
    for (auto& t : cached_dashboard_tasks_) if (t.status != "done") my_pending.push_back(t);
    task_table("##dash_tasks", my_pending);

    ImGui::Spacing();
    ImGui::Text("Live Activity");
    ImGui::BeginChild("##activity", ImVec2(0, 200), true);
    if (cached_activity_.empty()) {
        ImGui::TextColored(hex_to_imvec4("#6B7280"), "No activity yet.");
    } else {
        int shown = 0;
        for (auto& log : cached_activity_) {
            if (shown++ >= 12) break;
            // Mirrors Python: icon keyed on the raw action word, text is the action word itself.
            const char* icon = "*";
            if (log.action == "created") icon = "[+]";
            else if (log.action == "assigned" || log.action == "reassigned") icon = "[>]";
            else if (log.action == "closed") icon = "[x]";
            else if (log.action == "updated") icon = "[e]";
            std::string action_str = log.action.size() > 50 ? log.action.substr(0, 50) : log.action;
            ImGui::Text("%s Ticket #%d: %s", icon, log.ticket_id, action_str.c_str());
            ImGui::SameLine();
            ImGui::TextColored(hex_to_imvec4("#6B7280"), "  by %s  %s",
                                log.user_name.c_str(), log.timestamp.substr(0, 16).c_str());
        }
    }
    ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────
// shared TICKET TABLE widget
// ─────────────────────────────────────────────────────────────────────────
void App::ticket_table(const char* id, std::vector<Ticket>& tickets, bool selectable, std::vector<int>* selected_ids) {
    if (tickets.empty()) {
        ImGui::BeginChild(id, ImVec2(0, 60), true);
        ImGui::TextColored(hex_to_imvec4("#6B7280"), "No tickets.");
        ImGui::EndChild();
        return;
    }
    float h = std::min(360.0f, 32.0f * (tickets.size() + 1) + 12.0f);
    ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                             ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable(id, selectable ? 10 : 9, flags, ImVec2(0, h))) return;

    if (selectable) ImGui::TableSetupColumn("Sel", ImGuiTableColumnFlags_WidthFixed, 28);
    ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 45);
    ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn("Priority", ImGuiTableColumnFlags_WidthFixed, 70);
    ImGui::TableSetupColumn("Assigned", ImGuiTableColumnFlags_WidthFixed, 130);
    ImGui::TableSetupColumn("Workplace", ImGuiTableColumnFlags_WidthFixed, 80);
    ImGui::TableSetupColumn("Elapsed", ImGuiTableColumnFlags_WidthFixed, 70);
    ImGui::TableSetupColumn("Att.", ImGuiTableColumnFlags_WidthFixed, 36);
    ImGui::TableSetupColumn("##open", ImGuiTableColumnFlags_WidthFixed, 60);
    ImGui::TableHeadersRow();

    for (auto& t : tickets) {
        ImGui::TableNextRow();
        int col = 0;
        if (selectable) {
            ImGui::TableSetColumnIndex(col++);
            bool sel = selected_ids && std::find(selected_ids->begin(), selected_ids->end(), t.id) != selected_ids->end();
            std::string cb_id = "##sel" + std::to_string(t.id);
            if (ImGui::Checkbox(cb_id.c_str(), &sel) && selected_ids) {
                if (sel) selected_ids->push_back(t.id);
                else selected_ids->erase(std::remove(selected_ids->begin(), selected_ids->end(), t.id), selected_ids->end());
            }
        }
        ImGui::TableSetColumnIndex(col++);
        ImGui::Text("%d", t.id);

        ImGui::TableSetColumnIndex(col++);
        std::string clean = util::clean_ticket_title(t.title);
        if (clean.size() > 60) clean = clean.substr(0, 60) + "...";
        ImGui::TextUnformatted(clean.c_str());

        ImGui::TableSetColumnIndex(col++);
        ImGui::TextColored(status_color_vec(t.status), "%s", t.status.c_str());

        ImGui::TableSetColumnIndex(col++);
        ImGui::TextColored(priority_color_vec(t.priority), "%s", t.priority.c_str());

        ImGui::TableSetColumnIndex(col++);
        ImGui::TextUnformatted(t.assigned_to.empty() ? "-" : t.assigned_to.c_str());

        ImGui::TableSetColumnIndex(col++);
        std::string wp = t.workplace;
        if (wp.empty()) {
            wp = util::detect_workplace_from_title(t.title);
            if (!wp.empty()) db_->set_workplace_if_missing(t.id, wp);
        }
        ImGui::TextUnformatted(wp.empty() ? "-" : wp.c_str());

        ImGui::TableSetColumnIndex(col++);
        std::string end_ts = t.status == "closed" ? t.closed_at : "";
        ImGui::TextUnformatted(util::elapsed_str(t.created_at, end_ts).c_str());

        ImGui::TableSetColumnIndex(col++);
        bool has_att = db_->has_attachments(t.id);
        ImGui::TextUnformatted(has_att ? "[Y]" : "-");

        ImGui::TableSetColumnIndex(col++);
        std::string btn_id = "Open##" + std::to_string(t.id);
        if (ImGui::SmallButton(btn_id.c_str())) {
            detail_ticket_id_ = t.id;
            open_detail_modal_ = true;
        }
    }
    ImGui::EndTable();
}

// ─────────────────────────────────────────────────────────────────────────
// shared TASK TABLE widget
// ─────────────────────────────────────────────────────────────────────────
void App::task_table(const char* id, std::vector<TaskItem>& tasks) {
    if (tasks.empty()) {
        ImGui::BeginChild(id, ImVec2(0, 50), true);
        ImGui::TextColored(hex_to_imvec4("#6B7280"), "No tasks.");
        ImGui::EndChild();
        return;
    }
    float h = std::min(300.0f, 32.0f * (tasks.size() + 1) + 12.0f);
    ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                             ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable(id, 6, flags, ImVec2(0, h))) return;
    ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 45);
    ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 100);
    ImGui::TableSetupColumn("Assigned", ImGuiTableColumnFlags_WidthFixed, 140);
    ImGui::TableSetupColumn("Created", ImGuiTableColumnFlags_WidthFixed, 110);
    ImGui::TableSetupColumn("##open", ImGuiTableColumnFlags_WidthFixed, 60);
    ImGui::TableHeadersRow();
    for (auto& t : tasks) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0); ImGui::Text("%d", t.id);
        ImGui::TableSetColumnIndex(1);
        std::string title = t.title.size() > 60 ? t.title.substr(0, 60) + "..." : t.title;
        ImGui::TextUnformatted(title.c_str());
        ImGui::TableSetColumnIndex(2);
        ImVec2 c;
        std::string col = task_status_color(t.status);
        ImGui::TextColored(hex_to_imvec4(col.c_str()), "%s", t.status.c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::TextUnformatted(t.assigned_to.empty() ? "-" : t.assigned_to.c_str());
        ImGui::TableSetColumnIndex(4);
        ImGui::TextUnformatted(t.created_at.substr(0, 10).c_str());
        ImGui::TableSetColumnIndex(5);
        std::string btn_id = "Open##task" + std::to_string(t.id);
        if (ImGui::SmallButton(btn_id.c_str())) {
            detail_task_id_ = t.id;
            open_task_modal_ = true;
        }
    }
    ImGui::EndTable();
}

// ─────────────────────────────────────────────────────────────────────────
// TICKET DETAIL MODAL
// ─────────────────────────────────────────────────────────────────────────
void App::render_ticket_detail_modal() {
    if (open_detail_modal_) {
        ImGui::OpenPopup("Ticket Detail");
        open_detail_modal_ = false;
        show_edit_dialog_ = false;
        show_close_dialog_ = false;
        close_parent_after_subdialog_ = false;
        add_photo_error_.clear();
        reassign_user_index_ = 0;
        assign_user_index_ = 0;
    }
    if (detail_ticket_id_ == 0) return;

    ImGui::SetNextWindowSize(ImVec2(640, 620), ImGuiCond_FirstUseEver);
    if (ImGui::BeginPopupModal("Ticket Detail", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        Ticket t;
        if (!db_->get_ticket(detail_ticket_id_, t)) {
            ImGui::Text("Ticket not found.");
            if (ImGui::Button("Close")) { detail_ticket_id_ = 0; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
            return;
        }
        std::string user = get_current_user();

        ImGui::Text("#%d  %s", t.id, t.title.c_str());
        ImGui::TextColored(status_color_vec(t.status), "Status: %s", t.status.c_str());
        ImGui::SameLine(); ImGui::TextColored(priority_color_vec(t.priority), "| Priority: %s", t.priority.c_str());
        ImGui::SameLine(); ImGui::TextDisabled("| Created by: %s", t.created_by.c_str());
        ImGui::Separator();

        ImGui::BeginChild("##info", ImVec2(0, 140), true);
        ImGui::TextDisabled("Assigned to"); ImGui::SameLine(160); ImGui::TextUnformatted(nz(t.assigned_to));
        ImGui::TextDisabled("Workplace");   ImGui::SameLine(160); ImGui::TextUnformatted(nz(t.workplace));
        ImGui::TextDisabled("Created");     ImGui::SameLine(160); ImGui::TextUnformatted(t.created_at.substr(0,16).c_str());
        std::string end_ts = t.status == "closed" ? t.closed_at : "";
        ImGui::TextDisabled("Elapsed");     ImGui::SameLine(160); ImGui::TextUnformatted(util::elapsed_str(t.created_at, end_ts).c_str());
        if (!t.slack_msg_id.empty()) {
            ImGui::TextDisabled("Slack msg"); ImGui::SameLine(160); ImGui::TextUnformatted(t.slack_msg_id.c_str());
        }
        ImGui::EndChild();

        ImGui::TextColored(ImVec4(1,1,1,1), "Description:");
        ImGui::BeginChild("##desc", ImVec2(0, 90), true);
        ImGui::TextWrapped("%s", t.description.empty() ? "(none)" : t.description.c_str());
        ImGui::EndChild();

        if (t.status == "closed") {
            ImGui::TextColored(ImVec4(1,1,1,1), "Resolution:");
            ImGui::BeginChild("##res", ImVec2(0, 60), true);
            ImGui::TextWrapped("%s", t.resolution.c_str());
            ImGui::EndChild();
        }

        // ── attachments ──────────────────────────────────────────────────
        ImGui::Spacing();
        ImGui::Text("Attachments");
        ImGui::SameLine();
        if (ImGui::SmallButton("Add Photo")) {
            const char* filters[] = {"*.png", "*.jpg", "*.jpeg", "*.gif", "*.bmp"};
            const char* path = tinyfd_openFileDialog("Select photo", "", 5, filters, "Images", 0);
            if (path) {
                std::ifstream f(path, std::ios::binary);
                if (f) {
                    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                    std::string fname = fs::path(path).filename().string();
                    db_->add_attachment(t.id, fname, data, user);
                } else {
                    add_photo_error_ = "Could not read file.";
                }
            }
        }
        if (!add_photo_error_.empty()) ImGui::TextColored(hex_to_imvec4("#EF4444"), "%s", add_photo_error_.c_str());

        auto atts = db_->get_attachments(t.id);
        ImGui::BeginChild("##atts", ImVec2(0, 70), true);
        if (atts.empty()) {
            ImGui::TextColored(hex_to_imvec4("#6B7280"), "No attachments.");
        } else {
            for (auto& a : atts) {
                ImGui::BulletText("%s  (%zu KB, by %s)", a.filename.c_str(), a.data.size() / 1024, a.uploaded_by.c_str());
            }
        }
        ImGui::EndChild();

        ImGui::Spacing();
        ImGui::Separator();

        // ── action buttons ───────────────────────────────────────────────
        if (ImGui::Button("Edit")) {
            set_buf(edit_title_buf_, t.title);
            set_buf(edit_desc_buf_, t.description);
            show_edit_dialog_ = true;
        }
        ImGui::SameLine();

        auto others = other_user_names(user);
        static std::vector<std::string> all_names_cache;
        all_names_cache = all_user_names();
        ImGui::SetNextItemWidth(160);
        ImGui::Combo("##reassign", &reassign_user_index_,
            [](void* data, int idx, const char** out) {
                auto* v = static_cast<std::vector<std::string>*>(data);
                *out = (*v)[idx].c_str(); return true;
            }, &all_names_cache, (int)all_names_cache.size());
        ImGui::SameLine();
        if (ImGui::Button("Reassign") && !all_names_cache.empty()) {
            db_->reassign_ticket_any(t.id, all_names_cache[reassign_user_index_], user);
        }

        if (t.status != "closed") {
            if (t.assigned_to.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Claim Ticket")) db_->assign_ticket(t.id, user, user);
            }
            ImGui::SameLine();
            if (ImGui::Button("Close Ticket")) {
                set_buf(close_problem_buf_, t.description);
                std::fill(close_resolution_buf_.begin(), close_resolution_buf_.end(), 0);
                show_close_dialog_ = true;
            }
            if (t.assigned_to.empty() && !others.empty()) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(140);
                ImGui::Combo("##assign", &assign_user_index_,
                    [](void* data, int idx, const char** out) {
                        auto* v = static_cast<std::vector<std::string>*>(data);
                        *out = (*v)[idx].c_str(); return true;
                    }, &others, (int)others.size());
                ImGui::SameLine();
                if (ImGui::Button("Assign")) db_->assign_ticket(t.id, others[assign_user_index_], user);
            }
        }

        ImGui::Spacing();
        if (ImGui::Button("Close Window", ImVec2(120, 0))) {
            detail_ticket_id_ = 0;
            ImGui::CloseCurrentPopup();
        }

        // ── edit sub-dialog ──────────────────────────────────────────────
        if (show_edit_dialog_) {
            ImGui::OpenPopup("Edit Ticket");
            ImGui::SetNextWindowSize(ImVec2(520, 320), ImGuiCond_FirstUseEver);
        }
        if (ImGui::BeginPopupModal("Edit Ticket", &show_edit_dialog_)) {
            ImGui::TextUnformatted("Title:");
            ImGui::InputText("##edit_title", edit_title_buf_.data(), edit_title_buf_.size());
            ImGui::TextUnformatted("Description:");
            ImGui::InputTextMultiline("##edit_desc", edit_desc_buf_.data(), edit_desc_buf_.size(), ImVec2(-1, 140));
            if (ImGui::Button("Save", ImVec2(100, 0))) {
                db_->update_ticket(t.id, buf_str(edit_title_buf_), buf_str(edit_desc_buf_), user);
                show_edit_dialog_ = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100, 0))) { show_edit_dialog_ = false; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }

        // ── close sub-dialog ─────────────────────────────────────────────
        if (show_close_dialog_) {
            ImGui::OpenPopup("Close Ticket");
            ImGui::SetNextWindowSize(ImVec2(520, 360), ImGuiCond_FirstUseEver);
        }
        if (ImGui::BeginPopupModal("Close Ticket", &show_close_dialog_)) {
            ImGui::Text("Close: #%d  %s", t.id, t.title.substr(0, 55).c_str());
            ImGui::TextDisabled("Assigned: %s  |  Priority: %s", nz(t.assigned_to), t.priority.c_str());
            ImGui::TextUnformatted("Problem description:");
            ImGui::InputTextMultiline("##close_problem", close_problem_buf_.data(), close_problem_buf_.size(), ImVec2(-1, 80));
            ImGui::TextUnformatted("How we fixed it (resolution):");
            ImGui::InputTextMultiline("##close_res", close_resolution_buf_.data(), close_resolution_buf_.size(), ImVec2(-1, 90));
            std::string btn = "Close Ticket #" + std::to_string(t.id);
            if (ImGui::Button(btn.c_str(), ImVec2(180, 38))) {
                db_->close_ticket(t.id, user, buf_str(close_resolution_buf_));
                show_close_dialog_ = false;
                close_parent_after_subdialog_ = true; // parent closes itself on its own frame, below
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100, 0))) { show_close_dialog_ = false; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }

        if (close_parent_after_subdialog_) {
            close_parent_after_subdialog_ = false;
            detail_ticket_id_ = 0;
            ImGui::CloseCurrentPopup(); // closes "Ticket Detail" from its own scope
        }
        ImGui::EndPopup();
    }
}

// ─────────────────────────────────────────────────────────────────────────
// TASK DETAIL MODAL
// ─────────────────────────────────────────────────────────────────────────
void App::render_task_detail_modal() {
    if (open_task_modal_) {
        ImGui::OpenPopup("Task Detail");
        open_task_modal_ = false;
        show_task_complete_dialog_ = false;
        task_reassign_index_ = 0;
    }
    if (detail_task_id_ == 0) return;

    ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_FirstUseEver);
    if (ImGui::BeginPopupModal("Task Detail", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        TaskItem t;
        if (!db_->get_task(detail_task_id_, t)) {
            ImGui::Text("Task not found.");
            if (ImGui::Button("Close")) { detail_task_id_ = 0; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
            return;
        }
        std::string user = get_current_user();
        std::string col = task_status_color(t.status);

        ImGui::Text("#%d  %s", t.id, t.title.c_str());
        ImGui::TextColored(hex_to_imvec4(col.c_str()), "%s", t.status.c_str());
        ImGui::SameLine(); ImGui::TextDisabled("| Created by: %s", t.created_by.c_str());
        ImGui::Separator();

        ImGui::BeginChild("##tinfo", ImVec2(0, 100), true);
        ImGui::TextDisabled("Assigned to"); ImGui::SameLine(160); ImGui::TextUnformatted(nz(t.assigned_to));
        ImGui::TextDisabled("Created");     ImGui::SameLine(160); ImGui::TextUnformatted(t.created_at.substr(0,16).c_str());
        if (!t.started_at.empty()) { ImGui::TextDisabled("Started"); ImGui::SameLine(160); ImGui::TextUnformatted(t.started_at.substr(0,16).c_str()); }
        if (!t.completed_at.empty()) { ImGui::TextDisabled("Completed"); ImGui::SameLine(160); ImGui::TextUnformatted(t.completed_at.substr(0,16).c_str()); }
        ImGui::EndChild();

        if (!t.description.empty()) {
            ImGui::TextUnformatted("Description:");
            ImGui::BeginChild("##tdesc", ImVec2(0, 70), true);
            ImGui::TextWrapped("%s", t.description.c_str());
            ImGui::EndChild();
        }
        if (!t.notes.empty()) {
            ImGui::TextUnformatted("Notes:");
            ImGui::BeginChild("##tnotes", ImVec2(0, 50), true);
            ImGui::TextWrapped("%s", t.notes.c_str());
            ImGui::EndChild();
        }

        ImGui::Spacing();
        if (t.status == "pending" && ImGui::Button("Start Task")) db_->start_task(t.id, user);
        if (t.status != "done") {
            ImGui::SameLine();
            if (ImGui::Button("Mark Done")) show_task_complete_dialog_ = true;
        }
        auto others = other_user_names(user);
        if (!others.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("Reassign:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150);
            ImGui::Combo("##task_reassign", &task_reassign_index_,
                [](void* data, int idx, const char** out) {
                    auto* v = static_cast<std::vector<std::string>*>(data);
                    *out = (*v)[idx].c_str(); return true;
                }, &others, (int)others.size());
            ImGui::SameLine();
            if (ImGui::Button("Reassign##task")) db_->assign_task(t.id, others[task_reassign_index_], user);
        }

        ImGui::Spacing();
        if (ImGui::Button("Close Window", ImVec2(120, 0))) { detail_task_id_ = 0; ImGui::CloseCurrentPopup(); }

        if (show_task_complete_dialog_) ImGui::OpenPopup("Complete Task");
        if (ImGui::BeginPopupModal("Complete Task", &show_task_complete_dialog_)) {
            ImGui::TextUnformatted("Add completion notes (optional):");
            ImGui::InputTextMultiline("##complete_notes", task_complete_notes_buf_.data(),
                                       task_complete_notes_buf_.size(), ImVec2(-1, 80));
            if (ImGui::Button("Confirm", ImVec2(100, 0))) {
                db_->complete_task(t.id, user, buf_str(task_complete_notes_buf_));
                std::fill(task_complete_notes_buf_.begin(), task_complete_notes_buf_.end(), 0);
                show_task_complete_dialog_ = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100, 0))) { show_task_complete_dialog_ = false; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }

        ImGui::EndPopup();
    }
}

// ─────────────────────────────────────────────────────────────────────────
// NOTIFICATIONS POPUP (drains the background-thread queue, one at a time)
// ─────────────────────────────────────────────────────────────────────────
void App::render_notifications_popup() {
    if (!popup_open_) {
        std::lock_guard<std::mutex> lock(popup_mtx_);
        if (!popup_queue_.empty()) {
            active_popup_text_ = popup_queue_.front();
            popup_queue_.pop_front();
            popup_open_ = true;
            ImGui::OpenPopup("Notification");
        }
    }
    if (ImGui::BeginPopupModal("Notification", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", active_popup_text_.c_str());
        if (ImGui::Button("OK", ImVec2(120, 0))) {
            popup_open_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ─────────────────────────────────────────────────────────────────────────
// ALL TICKETS
// ─────────────────────────────────────────────────────────────────────────
void App::render_tickets() {
    std::string user = get_current_user();
    ImGui::Text("All Tickets");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 190);
    if (ImGui::Button("New", ImVec2(80, 0))) {
        std::fill(nt_title_.begin(), nt_title_.end(), 0);
        std::fill(nt_desc_.begin(), nt_desc_.end(), 0);
        switch_screen(Screen::NewTicket);
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh", ImVec2(90, 0))) last_tickets_refresh_ = -1e9;

    static const char* filters[] = {"all", "open", "in_progress", "closed"};
    static const char* filter_labels[] = {"All", "Open", "In Progress", "Closed"};
    for (int i = 0; i < 4; ++i) {
        bool active = ticket_filter_ == filters[i];
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#2563EB"));
        if (ImGui::Button(filter_labels[i])) ticket_filter_ = filters[i];
        if (active) ImGui::PopStyleColor();
        if (i < 3) ImGui::SameLine();
    }

    double now = ImGui::GetTime();
    if (now - last_tickets_refresh_ > 5.0) {
        cached_ticket_list_ = db_->get_tickets(ticket_filter_ == "all" ? "" : ticket_filter_);
        last_tickets_refresh_ = now; last_sync_time_ = now;
    }

    ImGui::Spacing();
    ImGui::TextDisabled("Select tickets with the checkboxes, then:");
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#16A34A"));
    bool close_selected = ImGui::Button("Close Selected") && !batch_selected_ids_.empty();
    ImGui::PopStyleColor();
    if (close_selected) {
        batch_close_queue_ = batch_selected_ids_;
        batch_close_total_ = (int)batch_close_queue_.size();
        batch_close_done_ = 0;
        if (!batch_close_queue_.empty()) {
            Ticket bt;
            if (db_->get_ticket(batch_close_queue_.front(), bt)) set_buf(batch_close_problem_buf_, bt.description);
            std::fill(batch_close_resolution_buf_.begin(), batch_close_resolution_buf_.end(), 0);
            show_batch_close_dialog_ = true;
        }
    }

    ImGui::Spacing();
    ticket_table("##all_tickets", cached_ticket_list_, true, &batch_selected_ids_);

    if (show_batch_close_dialog_) ImGui::OpenPopup("Batch Close");
    if (ImGui::BeginPopupModal("Batch Close", &show_batch_close_dialog_)) {
        if (batch_close_queue_.empty()) {
            ImGui::Text("All selected tickets closed.");
            if (ImGui::Button("Done")) { show_batch_close_dialog_ = false; ImGui::CloseCurrentPopup(); }
        } else {
            int tid = batch_close_queue_.front();
            Ticket bt;
            db_->get_ticket(tid, bt);
            ImGui::Text("Close: #%d  %s  (%d/%d)", tid, bt.title.substr(0, 55).c_str(),
                        batch_close_done_ + 1, batch_close_total_);
            ImGui::TextDisabled("Assigned: %s  |  Priority: %s", nz(bt.assigned_to), bt.priority.c_str());
            ImGui::TextUnformatted("Problem description:");
            ImGui::InputTextMultiline("##bc_problem", batch_close_problem_buf_.data(), batch_close_problem_buf_.size(), ImVec2(-1, 70));
            ImGui::TextUnformatted("How we closed it (resolution):");
            ImGui::InputTextMultiline("##bc_res", batch_close_resolution_buf_.data(), batch_close_resolution_buf_.size(), ImVec2(-1, 80));
            std::string btn = "Close Ticket #" + std::to_string(tid);
            if (ImGui::Button(btn.c_str(), ImVec2(180, 36))) {
                db_->close_ticket(tid, user, buf_str(batch_close_resolution_buf_));
                batch_close_done_++;
                batch_close_queue_.erase(batch_close_queue_.begin());
                batch_selected_ids_.erase(std::remove(batch_selected_ids_.begin(), batch_selected_ids_.end(), tid), batch_selected_ids_.end());
                if (!batch_close_queue_.empty()) {
                    Ticket nb;
                    if (db_->get_ticket(batch_close_queue_.front(), nb)) set_buf(batch_close_problem_buf_, nb.description);
                    std::fill(batch_close_resolution_buf_.begin(), batch_close_resolution_buf_.end(), 0);
                } else {
                    last_tickets_refresh_ = -1e9;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Skip")) {
                batch_close_queue_.erase(batch_close_queue_.begin());
                if (!batch_close_queue_.empty()) {
                    Ticket nb;
                    if (db_->get_ticket(batch_close_queue_.front(), nb)) set_buf(batch_close_problem_buf_, nb.description);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel All")) { batch_close_queue_.clear(); show_batch_close_dialog_ = false; ImGui::CloseCurrentPopup(); }
        }
        ImGui::EndPopup();
    }
}

// ─────────────────────────────────────────────────────────────────────────
// NEW TICKET
// ─────────────────────────────────────────────────────────────────────────
void App::render_new_ticket() {
    std::string user = get_current_user();
    const UserInfo* info = find_user(user);
    bool is_leader = info && info->role == "leader";

    ImGui::Text("Create New Ticket");
    ImGui::Spacing();
    ImGui::BeginChild("##ntform", ImVec2(0, 0), true);

    ImGui::TextDisabled("Title *");
    ImGui::SameLine(140);
    ImGui::SetNextItemWidth(420);
    bool title_changed = ImGui::InputText("##nt_title", nt_title_.data(), nt_title_.size());

    static const char* priorities[] = {"low", "medium", "high", "critical"};
    ImGui::TextDisabled("Priority");
    ImGui::SameLine(140);
    ImGui::SetNextItemWidth(140);
    ImGui::Combo("##nt_priority", &nt_priority_index_, priorities, 4);

    std::string auto_wp = util::detect_workplace_from_title(buf_str(nt_title_));
    if (title_changed && !auto_wp.empty()) set_buf(nt_workplace_, auto_wp);
    ImGui::TextDisabled("Workplace");
    ImGui::SameLine(140);
    ImGui::SetNextItemWidth(180);
    ImGui::InputText("##nt_workplace", nt_workplace_.data(), nt_workplace_.size());
    if (!auto_wp.empty()) { ImGui::SameLine(); ImGui::TextColored(hex_to_imvec4("#60A5FA"), "(detected: %s)", auto_wp.c_str()); }

    std::vector<std::string> assign_opts = {"Unassigned"};
    if (is_leader) for (auto& n : all_user_names()) assign_opts.push_back(n);
    if (is_leader) {
        ImGui::TextDisabled("Assign to");
        ImGui::SameLine(140);
        ImGui::SetNextItemWidth(200);
        if (nt_assign_index_ >= (int)assign_opts.size()) nt_assign_index_ = 0;
        ImGui::Combo("##nt_assign", &nt_assign_index_,
            [](void* data, int idx, const char** out) {
                auto* v = static_cast<std::vector<std::string>*>(data);
                *out = (*v)[idx].c_str(); return true;
            }, &assign_opts, (int)assign_opts.size());
    }

    ImGui::TextDisabled("Description *");
    ImGui::InputTextMultiline("##nt_desc", nt_desc_.data(), nt_desc_.size(), ImVec2(-1, 160));

    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#16A34A"));
    bool submit = ImGui::Button("Create Ticket", ImVec2(150, 40));
    ImGui::PopStyleColor();
    if (submit) {
        std::string title = util::trim(buf_str(nt_title_));
        std::string desc = util::trim(buf_str(nt_desc_));
        if (title.empty() || desc.empty()) {
            ImGui::OpenPopup("Missing Fields");
        } else {
            std::string wp = util::trim(buf_str(nt_workplace_));
            std::string assign_to = (is_leader && nt_assign_index_ > 0) ? assign_opts[nt_assign_index_] : "";
            db_->create_ticket(title, desc, user, wp, priorities[nt_priority_index_], "", assign_to);
            std::fill(nt_title_.begin(), nt_title_.end(), 0);
            std::fill(nt_desc_.begin(), nt_desc_.end(), 0);
            std::fill(nt_workplace_.begin(), nt_workplace_.end(), 0);
            switch_screen(Screen::Tickets);
        }
    }
    if (ImGui::BeginPopupModal("Missing Fields", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Title and description are required.");
        if (ImGui::Button("OK")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────
// TASKS
// ─────────────────────────────────────────────────────────────────────────
void App::render_tasks() {
    std::string user = get_current_user();
    bool is_leader = (user == TASK_MANAGER);

    ImGui::Text("Tasks");
    if (is_leader) {
        ImGui::SameLine();
        if (ImGui::Button("New Task")) {
            std::fill(ntk_title_.begin(), ntk_title_.end(), 0);
            std::fill(ntk_desc_.begin(), ntk_desc_.end(), 0);
            std::fill(ntk_notes_.begin(), ntk_notes_.end(), 0);
            switch_screen(Screen::NewTask);
            return;
        }
    }
    static const char* filters[] = {"all", "pending", "in_progress", "done"};
    static const char* labels[] = {"All", "Pending", "In Progress", "Done"};
    for (int i = 0; i < 4; ++i) {
        bool active = task_filter_ == filters[i];
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#2563EB"));
        if (ImGui::Button(labels[i])) task_filter_ = filters[i];
        if (active) ImGui::PopStyleColor();
        if (i < 3) ImGui::SameLine();
    }

    double now = ImGui::GetTime();
    if (now - last_tasks_refresh_ > 5.0) {
        std::string assigned = is_leader ? "" : user;
        cached_task_list_ = db_->get_tasks(task_filter_ == "all" ? "" : task_filter_, assigned);
        last_tasks_refresh_ = now; last_sync_time_ = now;
    }
    ImGui::Spacing();
    task_table("##all_tasks", cached_task_list_);
}

// ─────────────────────────────────────────────────────────────────────────
// NEW TASK  (leader only, but reachable for anyone since sidebar always shows it —
// matches the Python UI, which likewise doesn't hide the nav item)
// ─────────────────────────────────────────────────────────────────────────
void App::render_new_task() {
    std::string user = get_current_user();
    ImGui::Text("Create New Task");
    ImGui::Spacing();
    ImGui::BeginChild("##ntkform", ImVec2(0, 0), true);

    ImGui::TextDisabled("Title *");
    ImGui::SameLine(140);
    ImGui::SetNextItemWidth(420);
    ImGui::InputText("##ntk_title", ntk_title_.data(), ntk_title_.size());

    auto names = all_user_names();
    if (ntk_assign_index_ >= (int)names.size()) ntk_assign_index_ = 0;
    ImGui::TextDisabled("Assign to *");
    ImGui::SameLine(140);
    ImGui::SetNextItemWidth(220);
    ImGui::Combo("##ntk_assign", &ntk_assign_index_,
        [](void* data, int idx, const char** out) {
            auto* v = static_cast<std::vector<std::string>*>(data);
            *out = (*v)[idx].c_str(); return true;
        }, &names, (int)names.size());

    ImGui::TextDisabled("Description");
    ImGui::InputTextMultiline("##ntk_desc", ntk_desc_.data(), ntk_desc_.size(), ImVec2(-1, 120));
    ImGui::TextDisabled("Notes (optional)");
    ImGui::InputTextMultiline("##ntk_notes", ntk_notes_.data(), ntk_notes_.size(), ImVec2(-1, 70));

    ImGui::Spacing();
    if (ImGui::Button("Create Task", ImVec2(140, 40))) {
        std::string title = util::trim(buf_str(ntk_title_));
        if (title.empty() || names.empty()) {
            ImGui::OpenPopup("Missing Fields2");
        } else {
            db_->create_task(title, buf_str(ntk_desc_), user, names[ntk_assign_index_], buf_str(ntk_notes_));
            std::fill(ntk_title_.begin(), ntk_title_.end(), 0);
            std::fill(ntk_desc_.begin(), ntk_desc_.end(), 0);
            std::fill(ntk_notes_.begin(), ntk_notes_.end(), 0);
            switch_screen(Screen::Tasks);
        }
    }
    if (ImGui::BeginPopupModal("Missing Fields2", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Title is required.");
        if (ImGui::Button("OK")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────
// SLACK PANEL
// ─────────────────────────────────────────────────────────────────────────
void App::kick_off_slack_fetch() {
    if (slack_loading_) return;
    slack_loading_ = true;
    std::thread([this]() {
        auto msgs = slack_client.get_messages(30);
        {
            std::lock_guard<std::mutex> lock(slack_mtx_);
            slack_messages_ = std::move(msgs);
        }
        slack_loading_ = false;
    }).detach();
}

void App::kick_off_slack_auth_check() {
    std::thread([this]() {
        SlackAuthStatus status = slack_client.test_auth();
        {
            std::lock_guard<std::mutex> lock(slack_status_mtx_);
            slack_auth_status_ = status;
            slack_auth_checked_ = true;
        }
    }).detach();
}

void App::render_slack() {
    std::string user = get_current_user();
    ImGui::Text("Slack: #%s", configured_slack_channel_name().c_str());
    ImGui::SameLine();
    if (ImGui::Button("Refresh") && !slack_loading_) kick_off_slack_fetch();
    ImGui::SameLine();
    if (ImGui::Button("Sync to Tickets")) {
        int created = 0;
        std::string err;
        try {
            std::lock_guard<std::mutex> lock(slack_mtx_);
            for (auto& m : slack_messages_) {
                if (m.text.empty() || m.ts == "0") continue;
                if (m.user == "Slack" || m.user == "Slack Error" || m.user == "Error") continue;
                if (db_->ticket_exists_for_slack(m.ts)) continue;
                std::string title = m.text.substr(0, std::min<size_t>(80, m.text.size()));
                std::string wp = util::detect_workplace_from_title(title);
                db_->create_ticket(title, m.text, user, wp, "medium", m.ts, user);
                created++;
            }
        } catch (const std::exception& e) {
            err = e.what();
        }
        show_slack_action_popup_ = true;
        slack_action_popup_text_ = err.empty()
            ? (created > 0 ? ("Created " + std::to_string(created) + " ticket(s).")
                           : "No new messages to sync (all already have tickets, or none loaded — try Refresh first).")
            : ("Failed to sync: " + err);
        last_tickets_refresh_ = -1e9; // force All Tickets to pick up the new rows immediately
    }

    if (slack_loading_) ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "Loading messages...");

    // ── config diagnostics: what's actually configured right now ─────────
    ImGui::TextColored(hex_to_imvec4("#6B7280"), "Configured channel ID: %s",
                        configured_slack_channel_id().c_str());

    // ── background auto-sync status: makes a silently-failing sync visible ──
    {
        std::string last_result, last_time;
        int total_created;
        {
            std::lock_guard<std::mutex> lock(slack_sync_log_mtx_);
            last_result = slack_sync_last_result_;
            last_time = slack_sync_last_time_;
            total_created = slack_sync_tickets_created_;
        }
        if (last_time.empty()) {
            ImGui::TextColored(hex_to_imvec4("#6B7280"), "Auto-sync: waiting for first attempt (runs every 30s while logged in)...");
        } else {
            bool ok = last_result.rfind("OK", 0) == 0;
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
            ImGui::TextColored(hex_to_imvec4(ok ? "#6B7280" : "#EF4444"),
                                "Auto-sync (%s): %s  |  %d ticket(s) created this session",
                                last_time.c_str(), last_result.c_str(), total_created);
            ImGui::PopTextWrapPos();
        }
    }

    if (show_slack_action_popup_) { ImGui::OpenPopup("Slack Sync"); show_slack_action_popup_ = false; }
    if (ImGui::BeginPopupModal("Slack Sync", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", slack_action_popup_text_.c_str());
        if (ImGui::Button("OK", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // ── live Slack connection status (checked once at startup) ──────────
    {
        SlackAuthStatus st;
        bool checked;
        {
            std::lock_guard<std::mutex> lock(slack_status_mtx_);
            st = slack_auth_status_;
            checked = slack_auth_checked_;
        }
        ImGui::Spacing();
        if (!checked) {
            ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "Checking Slack connection...");
        } else if (st.live_ok) {
            ImGui::TextColored(hex_to_imvec4("#22C55E"), "Connected to Slack workspace \"%s\" as bot \"%s\"",
                                st.team.c_str(), st.bot_user.c_str());
        } else {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
            ImGui::TextColored(hex_to_imvec4("#EF4444"), "Slack not connected: %s", st.error.c_str());
            ImGui::PopTextWrapPos();
            if (ImGui::SmallButton("Retry")) {
                slack_client.force_rescan();
                {
                    std::lock_guard<std::mutex> lock2(slack_status_mtx_);
                    slack_auth_checked_ = false;
                }
                kick_off_slack_auth_check();
            }
        }
    }

    ImGui::Spacing();
    ImGui::BeginChild("##slackmsgs", ImVec2(0, 0), true);
    std::vector<SlackMessage> msgs_copy;
    { std::lock_guard<std::mutex> lock(slack_mtx_); msgs_copy = slack_messages_; }

    if (msgs_copy.empty() && !slack_loading_) {
        ImGui::TextColored(hex_to_imvec4("#EF4444"), "No messages found. Press Refresh.");
    }
    for (size_t i = 0; i < msgs_copy.size(); ++i) {
        auto& m = msgs_copy[i];
        bool is_error = (m.user == "Slack" || m.user == "Slack Error" || m.user == "Error");
        ImGui::PushID((int)i);
        ImGui::BeginChild("##card", ImVec2(0, is_error ? 50 : 90), true);
        const UserInfo* info = find_user(m.user);
        ImGui::TextColored(info ? hex_to_imvec4(info->color.c_str()) : ImVec4(1,1,1,1), "%s", m.user.c_str());
        ImGui::SameLine();
        ImGui::TextColored(hex_to_imvec4("#6B7280"), "%s", m.time.c_str());
        ImGui::TextWrapped("%s", m.text.c_str());
        if (!is_error) {
            bool already = db_->ticket_exists_for_slack(m.ts);
            if (already) {
                ImGui::TextColored(hex_to_imvec4("#22C55E"), "Ticket auto-created");
            } else {
                if (ImGui::SmallButton("Create Ticket")) {
                    std::string title = m.text.substr(0, std::min<size_t>(80, m.text.size()));
                    std::string wp = util::detect_workplace_from_title(title);
                    try {
                        int tid = db_->create_ticket(title, m.text, user, wp, "medium", m.ts, user);
                        show_slack_action_popup_ = true;
                        slack_action_popup_text_ = "Created ticket #" + std::to_string(tid) + ".";
                        last_tickets_refresh_ = -1e9;
                    } catch (const std::exception& e) {
                        show_slack_action_popup_ = true;
                        slack_action_popup_text_ = std::string("Failed to create ticket: ") + e.what();
                    }
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopID();
    }
    ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────
// STATISTICS
// ─────────────────────────────────────────────────────────────────────────
void App::render_stats() {
    ImGui::Text("Statistics");
    std::string month = util::current_month();
    ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "Month: %s", month.c_str());
    ImGui::Spacing();

    auto stats = db_->get_stats(month);
    struct Card { const char* label; int val; const char* color; };
    Card cards[] = {
        {"Total (month)", stats.total, "#60A5FA"},
        {"Closed (month)", stats.closed, "#22C55E"},
        {"Open (month)", stats.total - stats.closed, "#EF4444"},
    };
    for (auto& c : cards) {
        ImGui::BeginChild(c.label, ImVec2(180, 90), true);
        ImGui::PushStyleColor(ImGuiCol_Text, hex_to_imvec4(c.color));
        ImGui::SetCursorPosY(24);
        ImGui::SetCursorPosX((180 - ImGui::CalcTextSize(std::to_string(c.val).c_str()).x) / 2);
        ImGui::Text("%d", c.val);
        ImGui::PopStyleColor();
        ImGui::SetCursorPosX((180 - ImGui::CalcTextSize(c.label).x) / 2);
        ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "%s", c.label);
        ImGui::EndChild();
        ImGui::SameLine();
    }
    ImGui::NewLine();

    ImGui::Spacing();
    ImGui::Text("Tickets by Team Member (all time)");
    auto all_stats = db_->get_stats();
    int max_count = 1;
    for (auto& p : all_stats.by_user) max_count = std::max(max_count, p.count);
    for (auto& p : all_stats.by_user) {
        std::string label = p.key.empty() ? "Unassigned" : p.key;
        const UserInfo* info = find_user(p.key);
        ImGui::TextColored(info ? hex_to_imvec4(info->color.c_str()) : hex_to_imvec4("#9CA3AF"),
                            "%-24s", label.c_str());
        ImGui::SameLine(240);
        ImGui::ProgressBar((float)p.count / (float)max_count, ImVec2(300, 0),
                            std::to_string(p.count).c_str());
    }

    ImGui::Spacing();
    ImGui::Text("Tickets by Workplace (all time)");
    for (auto& p : all_stats.by_workplace) {
        std::string label = p.key.empty() ? "Unknown" : p.key;
        ImGui::Text("%-20s", label.c_str());
        ImGui::SameLine(220);
        ImGui::TextColored(hex_to_imvec4("#60A5FA"), "%d", p.count);
    }
}

// ─────────────────────────────────────────────────────────────────────────
// DAILY REPORT
// ─────────────────────────────────────────────────────────────────────────
void App::render_daily_report() {
    std::string user = get_current_user();
    std::string today = util::today_date();

    ImGui::Text("Daily Report - %s", today.c_str());
    ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "User: %s", user.c_str());

    auto my_tickets = db_->get_tickets_for_user_on_date(user, today);
    ImGui::TextColored(hex_to_imvec4("#60A5FA"), "Tickets today: %zu", my_tickets.size());

    if (!daily_report_loaded_for_today_) {
        auto existing = db_->get_daily_reports(today, today, user);
        if (!existing.empty()) {
            set_buf(daily_report_buf_, existing[0].content);
        } else {
            std::ostringstream os;
            os << "Daily Report - " << user << " - " << today << "\n\n";
            for (auto& t : my_tickets) {
                std::string icon = t.status == "open" ? "[OPEN]" : t.status == "in_progress" ? "[IN PROGRESS]" :
                                    t.status == "closed" ? "[CLOSED]" : "";
                os << "  #" << t.id << " " << icon << "  " << t.title << "\n";
                if (!t.resolution.empty()) os << "    Resolution: " << t.resolution << "\n";
            }
            os << "\nAdditional notes:";
            set_buf(daily_report_buf_, os.str());
        }
        daily_report_loaded_for_today_ = true;
    }

    ImGui::Spacing();
    ImGui::Text("Report Content:");
    ImGui::InputTextMultiline("##daily_report", daily_report_buf_.data(), daily_report_buf_.size(), ImVec2(-1, 320));

    ImGui::Spacing();
    if (ImGui::Button("Save Report", ImVec2(140, 38))) {
        std::string content = buf_str(daily_report_buf_);
        // trim trailing whitespace, mirroring Python's .strip()
        while (!content.empty() && std::isspace((unsigned char)content.back())) content.pop_back();
        db_->save_daily_report(user, content);
        ImGui::OpenPopup("Saved##daily");
    }
    if (ImGui::BeginPopupModal("Saved##daily", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Daily report saved.");
        if (ImGui::Button("OK")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// ─────────────────────────────────────────────────────────────────────────
// MONTHLY REPORT
// ─────────────────────────────────────────────────────────────────────────
void App::render_monthly_report() {
    std::string month = util::current_month();
    ImGui::Text("Monthly Report - %s", util::month_year_long().c_str());

    auto stats = db_->get_stats(month);
    auto month_tickets = db_->get_tickets_in_month(month);

    ImGui::BeginChild("##msum", ImVec2(0, 150), true);
    ImGui::Text("Month Summary");
    ImGui::Text("Total tickets: %d", stats.total);
    ImGui::Text("Closed: %d", stats.closed);
    ImGui::Text("Open/In progress: %d", stats.total - stats.closed);
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(1,1,1,1), "By team member:");
    for (auto& p : stats.by_user)
        ImGui::Text("  %s: %d tickets", p.key.empty() ? "Unassigned" : p.key.c_str(), p.count);
    ImGui::EndChild();

    ImGui::Spacing();
    ImGui::Text("Daily Reports This Month");
    std::string start = month + "-01", end = month + "-31";
    auto daily = db_->get_daily_reports(start, end);
    ImGui::BeginChild("##mdaily", ImVec2(0, 220), true);
    if (daily.empty()) {
        ImGui::TextColored(hex_to_imvec4("#6B7280"), "No daily reports this month.");
    }
    for (auto& r : daily) {
        const UserInfo* info = find_user(r.user_name);
        ImGui::TextColored(info ? hex_to_imvec4(info->color.c_str()) : ImVec4(1,1,1,1),
                            "%s  |  %s", r.report_date.c_str(), r.user_name.c_str());
        std::string content = r.content.size() > 300 ? r.content.substr(0, 300) : r.content;
        ImGui::TextWrapped("%s", content.c_str());
        ImGui::Separator();
    }
    ImGui::EndChild();

    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#1D4ED8"));
    bool do_export = ImGui::Button("Export PDF", ImVec2(140, 36));
    ImGui::PopStyleColor();
    static std::string exported_path;
    static bool show_exported_popup = false;
    if (do_export) {
        PdfWriter pdf;
        pdf.addTitle("Monthly Report \xE2\x80\x94 " + util::month_year_long());
        std::string team;
        for (auto& n : all_user_names()) { if (!team.empty()) team += ", "; team += n; }
        pdf.addText("Team: " + team);
        pdf.addSpacer();
        pdf.addText("Total tickets: " + std::to_string(stats.total) + "   Closed: " + std::to_string(stats.closed));
        pdf.addSpacer();

        std::vector<std::string> headers = {"#", "Title", "Status", "Assigned", "Workplace", "Created", "Closed", "Time"};
        std::vector<std::vector<std::string>> rows;
        for (auto& t : month_tickets) {
            std::string end_ts = t.status == "closed" ? t.closed_at : "";
            rows.push_back({
                std::to_string(t.id), t.title.substr(0, 40), t.status, t.assigned_to, t.workplace,
                t.created_at.substr(0, 10), t.status == "closed" ? t.closed_at.substr(0, 10) : "",
                util::elapsed_str(t.created_at, end_ts)
            });
        }
        if (!rows.empty()) pdf.addTable(headers, rows, {0.5f, 2.2f, 1.0f, 1.3f, 1.0f, 1.0f, 1.0f, 0.9f});
        pdf.addSpacer();
        pdf.addHeading("Daily Reports");
        for (auto& r : daily) {
            pdf.addHeading(r.report_date + " \xE2\x80\x94 " + r.user_name);
            pdf.addText(r.content);
            pdf.addSpacer(6);
        }
        exported_path = (app_dir() / ("monthly_report_" + month + ".pdf")).string();
        pdf.save(exported_path);
        show_exported_popup = true;
        ImGui::OpenPopup("Exported##monthly");
    }
    ImGui::SameLine();
    ImGui::TextColored(hex_to_imvec4("#6B7280"), "Saved to your TicketApp folder");

    if (ImGui::BeginPopupModal("Exported##monthly", &show_exported_popup)) {
        ImGui::TextWrapped("PDF saved:\n%s", exported_path.c_str());
        ImGui::Separator();
        ImGui::TextWrapped("Start a NEW MONTH? This will archive ALL current tickets and reset to 0.\n"
                            "All data is safely preserved in the archive.");
        if (ImGui::Button("Yes, archive & start new month", ImVec2(260, 34))) {
            db_->archive_all_tickets();
            show_exported_popup = false;
            ImGui::CloseCurrentPopup();
            switch_screen(Screen::Dashboard);
        }
        ImGui::SameLine();
        if (ImGui::Button("Not now", ImVec2(100, 34))) { show_exported_popup = false; ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

// ─────────────────────────────────────────────────────────────────────────
// SETTINGS
// ─────────────────────────────────────────────────────────────────────────
void App::render_settings() {
    std::string user = get_current_user();
    ImGui::Text("Settings");
    ImGui::Spacing();

    // ── config.json validation results (checked once at startup) ────────
    if (!config_warnings_.empty()) {
        float h = std::min(140.0f, 20.0f * config_warnings_.size() + 34.0f);
        ImGui::BeginChild("##configwarnings", ImVec2(0, h), true);
        ImGui::TextColored(hex_to_imvec4("#F59E0B"), "config.json: %zu item(s) need attention",
                            config_warnings_.size());
        for (auto& w : config_warnings_) ImGui::BulletText("%s", w.c_str());
        ImGui::EndChild();
        ImGui::Spacing();
    } else {
        ImGui::TextColored(hex_to_imvec4("#22C55E"), "config.json: all entries look valid.");
        ImGui::Spacing();
    }

    // ── OS login username mapping ───────────────────────────────────────
    ImGui::BeginChild("##winmap", ImVec2(0, 210), true);
    ImGui::Text("Login Auto-Detect - OS Username Mapping");
    ImGui::TextWrapped("Map each teammate to their Windows/OS login username so TicketApp "
                        "signs them in automatically on that machine.");
    ImGui::TextColored(hex_to_imvec4("#60A5FA"), "Your current OS username: %s",
                        platform::current_os_username().c_str());
    size_t idx = 0;
    for (auto& [uname, info] : users_ordered()) {
        ImGui::TextColored(hex_to_imvec4(info.color.c_str()), "%-20s", uname.c_str());
        ImGui::SameLine(200);
        ImGui::SetNextItemWidth(200);
        std::string id = "##winmap" + std::to_string(idx);
        ImGui::InputText(id.c_str(), win_map_entries_[idx].data(), win_map_entries_[idx].size());
        ++idx;
    }
    if (ImGui::Button("Save Mapping")) {
        nlohmann::json new_map = nlohmann::json::object();
        idx = 0;
        for (auto& [uname, info] : users_ordered()) {
            std::string val = util::to_lower(util::trim(buf_str(win_map_entries_[idx])));
            if (!val.empty()) new_map[val] = uname;
            ++idx;
        }
        config_["win_user_map"] = new_map;
        save_config(config_);
        config_warnings_ = validate_config(config_);
        settings_message_ = "Windows login mapping saved. Next login will auto-detect users.";
    }
    ImGui::EndChild();

    // ── Change password ─────────────────────────────────────────────────
    ImGui::Spacing();
    ImGui::Text("Change Password");
    ImGui::BeginChild("##pwchange", ImVec2(0, 150), true);
    ImGui::SetNextItemWidth(280);
    ImGui::InputText("##old_pw", old_pw_buf_.data(), old_pw_buf_.size(), ImGuiInputTextFlags_Password);
    ImGui::SameLine(); ImGui::TextDisabled("Current password");
    ImGui::SetNextItemWidth(280);
    ImGui::InputText("##new_pw", new_pw_buf_.data(), new_pw_buf_.size(), ImGuiInputTextFlags_Password);
    ImGui::SameLine(); ImGui::TextDisabled("New password");
    ImGui::SetNextItemWidth(280);
    ImGui::InputText("##new_pw2", new_pw2_buf_.data(), new_pw2_buf_.size(), ImGuiInputTextFlags_Password);
    ImGui::SameLine(); ImGui::TextDisabled("Confirm new password");
    if (ImGui::Button("Change Password")) {
        std::string old_pw = buf_str(old_pw_buf_), new_pw = buf_str(new_pw_buf_), new_pw2 = buf_str(new_pw2_buf_);
        if (!db_->check_login(user, old_pw)) {
            settings_message_ = "Error: current password incorrect.";
        } else if (new_pw != new_pw2) {
            settings_message_ = "Error: passwords don't match.";
        } else if (new_pw.size() < 6) {
            settings_message_ = "Error: password must be at least 6 characters.";
        } else {
            db_->change_password(user, new_pw);
            std::fill(old_pw_buf_.begin(), old_pw_buf_.end(), 0);
            std::fill(new_pw_buf_.begin(), new_pw_buf_.end(), 0);
            std::fill(new_pw2_buf_.begin(), new_pw2_buf_.end(), 0);
            settings_message_ = "Password updated.";
        }
    }
    ImGui::EndChild();
    if (!settings_message_.empty()) ImGui::TextColored(hex_to_imvec4("#60A5FA"), "%s", settings_message_.c_str());
    ImGui::TextColored(hex_to_imvec4("#6B7280"), "Data stored in: %s", app_dir().string().c_str());
    if (db_->is_networked()) {
        ImGui::TextColored(hex_to_imvec4("#22C55E"),
            "Tickets database: shared with the team (K:/Inventory/TicketApp/tickets.db)");
    } else {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
        ImGui::TextColored(hex_to_imvec4("#F59E0B"),
            "Tickets database: LOCAL ONLY - the K: network drive isn't mapped/reachable on "
            "this machine, so tickets created here won't be visible to your teammates, and "
            "vice versa, until it's mapped and the app is restarted.");
        ImGui::PopTextWrapPos();
    }

    // ── Startup (Windows only) ──────────────────────────────────────────
    ImGui::Spacing();
    ImGui::Text("Startup");
    ImGui::BeginChild("##startup", ImVec2(0, 60), true);
    bool current = platform::is_autorun_enabled();
    if (ImGui::Checkbox("Run TicketApp automatically at system startup", &current)) {
        if (!platform::set_autorun_enabled(current)) {
#if !defined(_WIN32)
            settings_message_ = "Startup toggling is only implemented on Windows in this build.";
#endif
        }
    }
    ImGui::EndChild();

    // ── Clean history ────────────────────────────────────────────────────
    ImGui::Spacing();
    ImGui::Text("Clean History");
    ImGui::BeginChild("##cleanhist", ImVec2(0, 140), true);
    ImGui::TextColored(hex_to_imvec4("#9CA3AF"), "Remove old tickets from the database to keep it clean.");
    static const char* modes[] = {"closed_old", "all_closed", "all"};
    static const char* labels[] = {
        "Delete closed tickets older than 90 days",
        "Delete ALL closed tickets",
        "Delete ALL tickets (use with caution)"
    };
    for (int i = 0; i < 3; ++i) ImGui::RadioButton(labels[i], &clean_mode_index_, i);
    ImGui::PushStyleColor(ImGuiCol_Button, hex_to_imvec4("#7F1D1D"));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hex_to_imvec4("#991B1B"));
    if (ImGui::Button("Clean History")) ImGui::OpenPopup("Confirm Clean");
    ImGui::PopStyleColor(2);
    if (ImGui::BeginPopupModal("Confirm Clean", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("This will permanently delete %s.\nThis cannot be undone.", labels[clean_mode_index_]);
        if (ImGui::Button("Delete", ImVec2(100, 0))) {
            db_->clean_history(modes[clean_mode_index_]);
            last_dashboard_refresh_ = -1e9;
            last_tickets_refresh_ = -1e9;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
}

} // namespace app::gui
