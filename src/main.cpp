#include "hs/http/request.hpp"
#include "hs/http/response.hpp"
#include "hs/http/router.hpp"
#include "hs/server/config.hpp"
#include "hs/server/server.hpp"
#include "hs/util/logger.hpp"
#include "hs/version.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

std::string build_demo_html() {
  static constexpr std::string_view kDemoPart1 = R"HS_DEMO_HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>hs — C++20 HTTP/1.1 Server Demo</title>
<style>
:root{--bg:#0f172a;--panel:#1e293b;--panel2:#0b1220;--border:#334155;--text:#f1f5f9;--muted:#94a3b8;--accent:#38bdf8;--accent2:#22c55e;--warn:#f59e0b;--err:#f87171}
*{box-sizing:border-box}
body{margin:0;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text);line-height:1.5;padding:24px}
.wrap{max-width:920px;margin:0 auto}
header{margin-bottom:24px;padding-bottom:16px;border-bottom:1px solid var(--border)}
.badge{display:inline-block;font-size:12px;font-weight:600;letter-spacing:.04em;text-transform:uppercase;color:var(--accent);background:rgba(56,189,248,.12);border:1px solid rgba(56,189,248,.35);padding:4px 10px;border-radius:999px;margin-bottom:10px}
h1{margin:0 0 6px;font-size:28px;letter-spacing:-.02em}
.sub{margin:0;color:var(--muted);font-size:15px}
.grid{display:grid;grid-template-columns:1fr;gap:18px}
@media(min-width:760px){.grid{grid-template-columns:1fr 1.25fr}}
.card{background:var(--panel);border:1px solid var(--border);border-radius:12px;padding:18px}
.card-head{display:flex;align-items:center;justify-content:space-between;gap:12px;margin-bottom:14px}
h2{margin:0;font-size:16px;font-weight:600}
.stats{display:grid;grid-template-columns:repeat(3,1fr);gap:10px;margin-bottom:14px}
.stat{background:var(--panel2);border:1px solid var(--border);border-radius:8px;padding:10px 12px}
.stat-k{font-size:11px;text-transform:uppercase;letter-spacing:.05em;color:var(--muted)}
.stat-v{font-size:18px;font-weight:700;font-family:ui-monospace,SFMono-Regular,Menlo,monospace;margin-top:2px}
.eps{display:flex;flex-wrap:wrap;gap:6px}
.ep{font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-size:12px;background:var(--panel2);border:1px solid var(--border);color:#cbd5e1;padding:4px 8px;border-radius:6px}
.ctrl{display:flex;flex-wrap:wrap;gap:8px;margin-bottom:10px;align-items:center}
input[type=text]{flex:1;min-width:150px;background:var(--panel2);color:var(--text);border:1px solid var(--border);border-radius:8px;padding:8px 10px;font-size:14px;font-family:ui-monospace,SFMono-Regular,Menlo,monospace}
input[type=text]:focus{outline:2px solid var(--accent);border-color:transparent}
button{cursor:pointer;background:var(--accent);color:#082f49;border:0;border-radius:8px;padding:8px 13px;font-size:13px;font-weight:700;transition:opacity .15s}
button:hover{opacity:.9}
button.sec{background:transparent;color:var(--text);border:1px solid var(--border);font-weight:600}
button.sec:hover{border-color:var(--accent);color:var(--accent)}
.out-bar{display:flex;align-items:center;justify-content:space-between;margin:14px 0 6px;font-size:12px;color:var(--muted)}
.status{font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-weight:700;color:var(--accent2)}
.status.err{color:var(--err)}
pre{margin:0 0 10px;background:var(--panel2);border:1px solid var(--border);border-radius:8px;padding:12px;font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-size:12.5px;overflow-x:auto;white-space:pre-wrap;word-break:break-word;color:#e2e8f0}
.lbl{font-size:11px;text-transform:uppercase;letter-spacing:.05em;color:var(--muted);margin:8px 0 4px}
footer{margin-top:18px;color:var(--muted);font-size:12px;text-align:center}
</style>
</head>
)HS_DEMO_HTML";

  static constexpr std::string_view kDemoPart2 = R"HS_DEMO_BODY(<body>
<div class="wrap">
<header>
  <div class="badge">C++20 · Zero Third-Party Deps · HTTP/1.1</div>
  <h1>hs — Multithreaded HTTP Server</h1>
  <p class="sub">This page is served directly by a from-scratch C++20 HTTP/1.1 server built on POSIX sockets, Linux eventfd, and a bounded worker thread pool.</p>
</header>
<div class="grid">
  <section class="card">
    <div class="card-head">
      <h2>Live Server Info (GET /info)</h2>
      <button id="btn-refresh" class="sec" type="button">Refresh</button>
    </div>
    <div class="stats">
      <div class="stat"><div class="stat-k">Version</div><div id="info-ver" class="stat-v">—</div></div>
      <div class="stat"><div class="stat-k">Port</div><div id="info-port" class="stat-v">—</div></div>
      <div class="stat"><div class="stat-k">Active Conns</div><div id="info-conns" class="stat-v">—</div></div>
    </div>
    <div class="lbl">Registered Endpoints</div>
    <div id="info-eps" class="eps"></div>
  </section>
  <section class="card">
    <div class="card-head">
      <h2>Interactive Endpoint Console</h2>
      <button id="btn-health" type="button">GET /health</button>
    </div>
    <div class="ctrl">
      <input id="in-name" type="text" value="world" aria-label="Name for /hello/:name">
      <button id="btn-hello" type="button">GET /hello/:name</button>
    </div>
    <div class="ctrl">
      <input id="in-echo" type="text" value="Hello from hs C++20!" aria-label="Body for POST /echo">
      <button id="btn-echo" type="button">POST /echo</button>
    </div>
    <div class="out-bar">
      <span id="out-req">Ready — click any endpoint to send a live request.</span>
      <span id="out-status" class="status"></span>
    </div>
    <div class="lbl">Response Headers</div>
    <pre id="out-headers">(none yet)</pre>
    <div class="lbl">Response Body</div>
    <pre id="out-body">(none yet)</pre>
  </section>
</div>
<footer>Self-contained demo served by hs with zero external assets or scripts.</footer>
</div>
<script>
(function(){
  var verEl=document.getElementById('info-ver');
  var portEl=document.getElementById('info-port');
  var connsEl=document.getElementById('info-conns');
  var epsEl=document.getElementById('info-eps');
  var reqEl=document.getElementById('out-req');
  var statusEl=document.getElementById('out-status');
  var hdrEl=document.getElementById('out-headers');
  var bodyEl=document.getElementById('out-body');
  var nameIn=document.getElementById('in-name');
  var echoIn=document.getElementById('in-echo');

  function renderEndpoints(list){
    while(epsEl.firstChild){epsEl.removeChild(epsEl.firstChild);}
    for(var i=0;i<list.length;i++){
      var chip=document.createElement('span');
      chip.className='ep';
      chip.textContent=String(list[i]);
      epsEl.appendChild(chip);
    }
  }

  function loadInfo(){
    fetch('/info').then(function(r){
      if(!r.ok){throw new Error('HTTP '+r.status);}
      return r.json();
    }).then(function(d){
      verEl.textContent=String(d.version);
      portEl.textContent=String(d.port);
      connsEl.textContent=String(d.active_connections);
      renderEndpoints(Array.isArray(d.endpoints)?d.endpoints:[]);
    }).catch(function(e){
      verEl.textContent='err';
      portEl.textContent='—';
      connsEl.textContent='—';
      renderEndpoints([String(e)]);
    });
  }

  function runRequest(method,url,body,extraHeaders){
    var t0=performance.now();
    reqEl.textContent=method+' '+url;
    statusEl.className='status';
    statusEl.textContent='...';
    var opts={method:method};
    if(extraHeaders){opts.headers=extraHeaders;}
    if(body!==undefined){opts.body=body;}
    fetch(url,opts).then(function(r){
      var ms=(performance.now()-t0).toFixed(1);
      var hdrLines=[];
      r.headers.forEach(function(v,k){hdrLines.push(k+': '+v);});
      return r.text().then(function(txt){
        statusEl.className=r.ok?'status':'status err';
        statusEl.textContent='HTTP '+r.status+' '+r.statusText+' ('+ms+' ms)';
        hdrEl.textContent=hdrLines.join('\n')||'(none)';
        bodyEl.textContent=txt;
      });
    }).catch(function(e){
      statusEl.className='status err';
      statusEl.textContent='NETWORK ERROR';
      hdrEl.textContent='(none)';
      bodyEl.textContent=String(e);
    });
  }

  document.getElementById('btn-refresh').addEventListener('click',loadInfo);
  document.getElementById('btn-health').addEventListener('click',function(){
    runRequest('GET','/health');
  });
  document.getElementById('btn-hello').addEventListener('click',function(){
    var nm=nameIn.value.trim()||'world';
    runRequest('GET','/hello/'+encodeURIComponent(nm));
  });
  document.getElementById('btn-echo').addEventListener('click',function(){
    runRequest('POST','/echo',echoIn.value,{'Content-Type':'text/plain; charset=utf-8'});
  });

  loadInfo();
})();
</script>
</body>
</html>
)HS_DEMO_BODY";

  std::string html;
  html.reserve(kDemoPart1.size() + kDemoPart2.size());
  html.append(kDemoPart1);
  html.append(kDemoPart2);
  return html;
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::string_view prog =
      (argc > 0 && argv[0] != nullptr) ? std::string_view{argv[0]} : std::string_view{"http_server"};

  const auto parsed = hs::server::parse_args(argc, argv);
  if (parsed.show_help) {
    std::cout << hs::server::usage(prog);
    return 0;
  }
  if (!parsed.error.empty()) {
    std::cerr << "Error: " << parsed.error << "\n" << hs::server::usage(prog);
    return 2;
  }

  hs::util::Logger::instance().set_level(parsed.config.log_level);

  // Ignore SIGPIPE globally and block SIGINT/SIGTERM before spawning any threads.
  struct sigaction pipe_act {};
  pipe_act.sa_handler = SIG_IGN;
  sigemptyset(&pipe_act.sa_mask);
  pipe_act.sa_flags = 0;
  if (::sigaction(SIGPIPE, &pipe_act, nullptr) != 0) {
    hs::util::log_error("Failed to ignore SIGPIPE");
    std::cerr << "Error: failed to ignore SIGPIPE\n";
    return 1;
  }

  sigset_t sigset;
  sigemptyset(&sigset);
  sigaddset(&sigset, SIGINT);
  sigaddset(&sigset, SIGTERM);
  if (::pthread_sigmask(SIG_BLOCK, &sigset, nullptr) != 0) {
    hs::util::log_error("Failed to block SIGINT/SIGTERM via pthread_sigmask");
    std::cerr << "Error: failed to configure signal mask\n";
    return 1;
  }

  const hs::server::HttpServer* server_ptr = nullptr;
  const std::string demo_html = build_demo_html();

  hs::http::Router router;
  router.add(hs::http::Method::Get, "/", [](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, "Hello from hs\n");
  });
  router.add(hs::http::Method::Get, "/health", [](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, "ok\n");
  });
  router.add(hs::http::Method::Get, "/info", [&server_ptr](const hs::http::HttpRequest&) {
    const std::uint16_t port = server_ptr != nullptr ? server_ptr->port() : std::uint16_t{0};
    const std::size_t active =
        server_ptr != nullptr ? server_ptr->active_connections() : std::size_t{0};
    std::string body = "{\"name\":\"hs\",\"version\":\"";
    body += hs::version();
    body += "\",\"port\":";
    body += std::to_string(port);
    body += ",\"active_connections\":";
    body += std::to_string(active);
    body +=
        ",\"endpoints\":[\"GET /\",\"GET /health\",\"GET /info\",\"GET /demo\",\"POST /echo\","
        "\"GET /hello/:name\"]}";
    return hs::http::HttpResponse::text(200, std::move(body), "application/json");
  });
  router.add(hs::http::Method::Get, "/demo", [demo_html](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, demo_html, "text/html; charset=utf-8");
  });
  router.add(hs::http::Method::Post, "/echo", [](const hs::http::HttpRequest& req) {
    const std::string content_type(
        req.headers.get("Content-Type").value_or("text/plain; charset=utf-8"));
    return hs::http::HttpResponse::text(200, req.body, content_type);
  });
  router.add(hs::http::Method::Get, "/hello/:name", [](const hs::http::HttpRequest& req) {
    return hs::http::HttpResponse::text(200, "Hello, " + req.path_params.at("name") + "!\n");
  });

  hs::server::HttpServer server(parsed.config, std::move(router));
  server_ptr = &server;
  try {
    server.start();
  } catch (const std::exception& ex) {
    hs::util::log_error(std::string("Server startup failed: ") + ex.what());
    std::cerr << "Error: " << ex.what() << "\n";
    return 1;
  }

  hs::util::log_info("hs/" + std::string(hs::version()) + " started on " + parsed.config.host +
                     ":" + std::to_string(server.port()));
  std::cout << "listening on http://" << parsed.config.host << ":" << server.port() << "\n"
            << std::flush;

  std::atomic<bool> done{false};
  std::thread signal_thread([&]() {
    while (!done.load(std::memory_order_acquire)) {
      timespec ts{};
      ts.tv_sec = 0;
      ts.tv_nsec = 100 * 1000 * 1000;  // 100 ms
      const int sig = ::sigtimedwait(&sigset, nullptr, &ts);
      if (sig == SIGINT || sig == SIGTERM) {
        hs::util::log_info("Received signal " + std::to_string(sig) + ", initiating graceful stop");
        server.stop();
        break;
      }
      if (sig < 0 && errno != EAGAIN && errno != EINTR) {
        hs::util::log_warn("sigtimedwait error: errno=" + std::to_string(errno));
      }
    }
  });

  int exit_code = 0;
  try {
    server.run();
  } catch (const std::exception& ex) {
    hs::util::log_error(std::string("Server runtime error: ") + ex.what());
    std::cerr << "Error: " << ex.what() << "\n";
    exit_code = 1;
  } catch (...) {
    hs::util::log_error("Server runtime error: unknown exception");
    std::cerr << "Error: unknown server error\n";
    exit_code = 1;
  }

  done.store(true, std::memory_order_release);
  if (signal_thread.joinable()) {
    signal_thread.join();
  }

  return exit_code;
}
