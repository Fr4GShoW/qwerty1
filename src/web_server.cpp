#include "web_server.hpp"
#include "util.hpp"
#include "common.hpp"
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <thread>
#include <iostream>

namespace app {

static constexpr int WEB_PORT = 8765;

// Identical HTML/CSS/JS payload to the Python app's mobile companion UI.
static const char* WEB_HTML = R"HTML(<!DOCTYPE html><html lang="en">
<head><meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>TicketApp</title>
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{background:#0F172A;color:#E2E8F0;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;font-size:15px}
header{background:#1E293B;padding:14px 16px;position:sticky;top:0;z-index:10;display:flex;align-items:center;gap:10px}
header h1{font-size:18px;font-weight:700;color:#60A5FA}
.filters{display:flex;gap:8px;padding:10px 12px;overflow-x:auto;background:#0F172A}
.filter-btn{padding:6px 14px;border-radius:20px;border:1px solid #334155;background:#1E293B;color:#94A3B8;font-size:13px;cursor:pointer;white-space:nowrap}
.filter-btn.active{background:#2563EB;color:#fff;border-color:#2563EB}
.card{background:#1E293B;border-radius:10px;margin:8px 12px;padding:14px;cursor:pointer}
.card:active{opacity:.75}
.card-id{color:#64748B;font-size:12px}
.card-title{font-size:15px;font-weight:600;margin:4px 0}
.card-row{display:flex;gap:8px;margin-top:6px;flex-wrap:wrap}
.badge{padding:3px 9px;border-radius:12px;font-size:12px;font-weight:600}
.s-open{background:#EF4444;color:#fff}.s-in_progress{background:#F59E0B;color:#000}.s-closed{background:#22C55E;color:#000}
.p-high{background:#DC2626;color:#fff}.p-medium{background:#F59E0B;color:#000}.p-low{background:#22C55E;color:#000}
.assign-box{color:#94A3B8;font-size:13px}
.detail{display:none;padding:0 12px 20px}
.back{background:#1E293B;padding:12px 16px;cursor:pointer;color:#60A5FA;font-size:14px}
.btn-me{background:#2563EB;color:#fff;border:none;padding:10px 20px;border-radius:8px;font-size:14px;cursor:pointer;margin:10px 0;width:100%}
.desc-box{background:#0F172A;padding:12px;border-radius:8px;margin:10px 0;color:#CBD5E1;font-size:14px;line-height:1.5}
.label{color:#64748B;font-size:12px;margin:12px 0 4px}
h2{font-size:16px;margin-bottom:8px;color:#F1F5F9}
.empty{text-align:center;padding:40px;color:#64748B}
</style></head><body>
<header><span style="font-size:22px">&#127915;</span><h1>TicketApp</h1></header>
<div id="list-view">
<div class="filters">
  <button class="filter-btn active" onclick="filterTickets('all',this)">All</button>
  <button class="filter-btn" onclick="filterTickets('open',this)">Open</button>
  <button class="filter-btn" onclick="filterTickets('in_progress',this)">In Progress</button>
  <button class="filter-btn" onclick="filterTickets('closed',this)">Closed</button>
</div>
<div id="tickets-container"></div>
</div>
<div id="detail-view" class="detail">
<div class="back" onclick="showList()">&larr; Back</div>
<div style="padding:0 12px" id="detail-content"></div>
</div>
<script>
let allTickets=[];let currentFilter='all';

async function loadTickets(){
  try{
    const r=await fetch('/api/tickets');
    allTickets=await r.json();
    renderTickets();
  }catch(e){
    document.getElementById('tickets-container').innerHTML='<div class="empty">Could not connect to TicketApp</div>';
  }
}

function renderTickets(){
  const t=allTickets.filter(tk=>currentFilter==='all'||tk.status===currentFilter);
  const c=document.getElementById('tickets-container');
  if(!t.length){c.innerHTML='<div class="empty">No tickets</div>';return}
  c.innerHTML=t.map(tk=>`
    <div class="card" onclick="showDetail(${tk.id})">
      <div class="card-id">#${tk.id} &middot; ${tk.workplace||''} &middot; ${tk.created_at?tk.created_at.slice(0,10):''}</div>
      <div class="card-title">${esc(tk.clean_title||tk.title)}</div>
      <div class="card-row">
        <span class="badge s-${tk.status}">${tk.status.replace('_',' ')}</span>
        <span class="badge p-${tk.priority}">${tk.priority}</span>
      </div>
      <div class="assign-box" style="margin-top:6px">
        ${tk.assigned_to?'&#128100; '+esc(tk.assigned_to):'<span style="color:#EF4444">Unassigned</span>'}
      </div>
    </div>`).join('');
}

function filterTickets(f,btn){
  currentFilter=f;
  document.querySelectorAll('.filter-btn').forEach(b=>b.classList.remove('active'));
  btn.classList.add('active');
  renderTickets();
}

async function showDetail(id){
  const tk=allTickets.find(t=>t.id===id);if(!tk)return;
  document.getElementById('list-view').style.display='none';
  const dv=document.getElementById('detail-view');
  dv.style.display='block';
  document.getElementById('detail-content').innerHTML=`
    <div class="label">#${tk.id}</div>
    <h2>${esc(tk.clean_title||tk.title)}</h2>
    <div class="card-row" style="margin:8px 0">
      <span class="badge s-${tk.status}">${tk.status.replace('_',' ')}</span>
      <span class="badge p-${tk.priority}">${tk.priority}</span>
      ${tk.workplace?'<span class="badge" style="background:#334155;color:#94A3B8">'+esc(tk.workplace)+'</span>':''}
    </div>
    <div class="label">Reported by</div><div>${esc(tk.created_by||'')}</div>
    <div class="label">Assigned to</div>
    <div id="assigned-disp">${tk.assigned_to?esc(tk.assigned_to):'<span style="color:#EF4444">Unassigned</span>'}</div>
    ${tk.status!=='closed'?`<select id="user-sel" style="margin-top:8px;padding:8px;background:#1E293B;color:#E2E8F0;border:1px solid #334155;border-radius:6px;width:100%;font-size:14px">
      <option value="">Select user to assign&hellip;</option>
      <option>Dumitru Stratila</option>
      <option>Tudor Onceanu</option>
      <option>Gabriel Tabacaru</option>
    </select>
    <button class="btn-me" onclick="assignTicket(${tk.id})">&#128100; Assign</button>`:''}
    <div class="label">Description</div>
    <div class="desc-box">${esc(tk.description||'No description')}</div>
    <div class="label">Created</div><div>${esc((tk.created_at||'').replace('T',' ').slice(0,16))}</div>
    ${tk.resolution?`<div class="label">Resolution</div><div class="desc-box">${esc(tk.resolution)}</div>`:''}
  `;
}

async function assignTicket(id){
  const sel=document.getElementById('user-sel');
  const user=sel?sel.value:'';
  if(!user){alert('Select a user first');return}
  try{
    const r=await fetch('/api/tickets/'+id+'/assign',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({user:user})});
    const j=await r.json();
    if(j.ok){document.getElementById('assigned-disp').textContent=user;await loadTickets();}
    else{alert('Error: '+j.error)}
  }catch(e){alert('Network error')}
}

function showList(){
  document.getElementById('detail-view').style.display='none';
  document.getElementById('list-view').style.display='block';
}

function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')}

loadTickets();
setInterval(loadTickets,30000);
</script></body></html>)HTML";

void start_web_server(Database* db) {
    std::thread([db]() {
        httplib::Server svr;

        svr.Get("/", [](const httplib::Request&, httplib::Response& res) {
            res.set_content(WEB_HTML, "text/html; charset=utf-8");
        });

        svr.Get("/api/tickets", [db](const httplib::Request&, httplib::Response& res) {
            auto tickets = db->get_tickets();
            nlohmann::json arr = nlohmann::json::array();
            for (auto& t : tickets) {
                arr.push_back({
                    {"id", t.id}, {"title", t.title},
                    {"clean_title", util::clean_ticket_title(t.title)},
                    {"description", t.description}, {"status", t.status},
                    {"priority", t.priority}, {"created_by", t.created_by},
                    {"assigned_to", t.assigned_to}, {"workplace", t.workplace},
                    {"created_at", t.created_at}, {"closed_at", t.closed_at},
                    {"resolution", t.resolution},
                });
            }
            res.set_content(arr.dump(), "application/json");
        });

        svr.Post(R"(/api/tickets/(\d+)/assign)", [db](const httplib::Request& req, httplib::Response& res) {
            int tid = std::atoi(req.matches[1].str().c_str());
            nlohmann::json out;
            try {
                auto body = nlohmann::json::parse(req.body, nullptr, false);
                std::string user = body.is_discarded() ? "" : body.value("user", "");
                for (auto& c : user) { /* trim handled below */ }
                user = util::trim(user);
                if (!find_user(user)) {
                    out = {{"ok", false}, {"error", "Unknown user"}};
                    res.status = 400;
                } else {
                    db->assign_ticket(tid, user, user);
                    out = {{"ok", true}};
                }
            } catch (const std::exception& e) {
                out = {{"ok", false}, {"error", e.what()}};
                res.status = 500;
            }
            res.set_content(out.dump(), "application/json");
        });

        std::cerr << "[web] TicketApp mobile companion listening on http://0.0.0.0:" << WEB_PORT << "\n";
        svr.listen("0.0.0.0", WEB_PORT);
    }).detach();
}

} // namespace app
