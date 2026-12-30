#include "net/save_upload_page.hpp"

#include <cstdio>
#include <string>

namespace acnh_manager::net {
namespace {

std::string EscapeJs(const std::string &text) {
    std::string out;
    out.reserve(text.size() + 16);
    for (const unsigned char c : text) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char escaped[7]{};
                    std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
                    out += escaped;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

}  // namespace

std::string BuildSaveUploadPage(const SaveUploadPageLabels &l) {
    const std::string labels =
        "{\"title\":\"" + EscapeJs(l.title) +
        "\",\"hint\":\"" + EscapeJs(l.hint) +
        "\",\"chooseTitle\":\"" + EscapeJs(l.choose_title) +
        "\",\"chooseHint\":\"" + EscapeJs(l.choose_hint) +
        "\",\"selected\":\"" + EscapeJs(l.selected) +
        "\",\"chooseFile\":\"" + EscapeJs(l.choose_file) +
        "\",\"upload\":\"" + EscapeJs(l.upload) +
        "\",\"uploading\":\"" + EscapeJs(l.uploading) +
        "\",\"complete\":\"" + EscapeJs(l.complete) +
        "\",\"completeHint\":\"" + EscapeJs(l.complete_hint) +
        "\",\"error\":\"" + EscapeJs(l.error) + "\"}";
    return R"HTML(<!doctype html>
<html lang="zh-Hans"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ACNH-Manager</title>
<style>
:root{--green:#16816f;--green2:#55b58d;--ink:#213a31;--muted:#6d7f76;--line:#dbe7df;--paper:#fff;--bg:#f2f7f1}
*{box-sizing:border-box}body{margin:0;min-height:100vh;color:var(--ink);font-family:-apple-system,BlinkMacSystemFont,"Segoe UI","PingFang SC","Microsoft YaHei",sans-serif;background:radial-gradient(circle at 92% 4%,rgba(155,216,187,.5),transparent 30%),radial-gradient(circle at 2% 70%,rgba(239,208,135,.28),transparent 30%),var(--bg)}
.shell{width:min(680px,calc(100% - 32px));margin:0 auto;padding:42px 0 48px}.brand{display:flex;align-items:center;gap:14px;margin-bottom:24px}.mark{display:grid;width:52px;height:52px;place-items:center;border-radius:18px;background:linear-gradient(145deg,#f2d997,#dcb457);box-shadow:0 12px 26px rgba(119,83,16,.16)}.mark svg{width:28px;height:28px;fill:#fff}.brand strong{display:block;font-size:21px;letter-spacing:-.2px}.brand span{display:block;margin-top:3px;color:var(--muted);font-size:13px}
.card{overflow:hidden;border:1px solid rgba(205,221,211,.9);border-radius:34px;background:rgba(255,255,255,.96);box-shadow:0 24px 70px rgba(35,73,57,.12)}.head{padding:32px 34px 24px;border-bottom:1px solid #edf2ee;background:linear-gradient(120deg,rgba(231,246,237,.7),rgba(255,255,255,.2))}.head h1{margin:0;font-size:31px;letter-spacing:-.5px}.head p{margin:9px 0 0;color:var(--muted);font-size:15px;line-height:1.55}.body{padding:28px 34px 34px}
.drop{display:flex;min-height:176px;padding:24px;border:2px dashed #bcd8ca;border-radius:28px;align-items:center;justify-content:center;text-align:center;background:linear-gradient(145deg,#f3fbf7,#fff);cursor:pointer;transition:.18s}.drop:hover{border-color:#67af94;transform:translateY(-1px)}.drop input{display:none}.upload-icon{display:flex;width:58px;height:58px;margin:0 auto 13px;border:1px solid #c4dfd1;border-radius:20px;align-items:center;justify-content:center;background:#e7f5ed}.upload-icon svg{width:29px;height:29px;fill:var(--green)}.drop-title{font-size:18px;font-weight:750}.drop-hint{margin-top:7px;color:var(--muted);font-size:13px}.selected{display:none;margin-top:14px;padding:14px 17px;border-radius:18px;color:#286d59;background:#e8f6ee;font-size:14px;word-break:break-all}.selected.show{display:block}.selected b{margin-right:8px}
.primary{width:100%;height:58px;margin-top:18px;border:0;border-radius:20px;color:#fff;background:linear-gradient(115deg,var(--green),var(--green2));box-shadow:0 14px 28px rgba(24,125,104,.22);font:inherit;font-size:17px;font-weight:760;cursor:pointer}.primary:disabled{cursor:not-allowed;opacity:.42;box-shadow:none}
.progress{display:none;margin-top:22px;padding:22px;border:1px solid var(--line);border-radius:24px;background:#fbfdfb}.progress.show{display:block}.progress-head{display:flex;justify-content:space-between;font-size:15px;font-weight:730}.percent{color:var(--green)}.track{height:13px;margin-top:17px;overflow:hidden;border-radius:99px;background:#e5ece8}.fill{width:0;height:100%;border-radius:inherit;background:linear-gradient(90deg,#1d8874,#73c79e);transition:width .16s ease}.bytes{margin-top:11px;color:var(--muted);font-size:13px;text-align:right}
.result{display:none;margin-top:20px;padding:20px;border-radius:24px;align-items:center;gap:15px}.result.show{display:flex}.result.ok{color:#226b57;background:#e6f5ed}.result.bad{color:#a34a43;background:#fff0ed}.result-icon{display:grid;width:44px;height:44px;flex:0 0 44px;place-items:center;border-radius:15px;color:#fff;font-size:23px;font-weight:800;background:#2b916f}.result.bad .result-icon{background:#c75a50}.result strong{display:block;font-size:17px}.result span{display:block;margin-top:4px;font-size:13px;line-height:1.5}
@media(max-width:520px){.shell{padding-top:22px}.head,.body{padding-right:22px;padding-left:22px}.head h1{font-size:27px}.card{border-radius:28px}.primary{height:56px}}
</style>
<main class="shell"><div class="brand"><div class="mark"><svg viewBox="0 0 256 256"><path d="M224 144v64a8 8 0 0 1-8 8H40a8 8 0 0 1-8-8v-64a8 8 0 0 1 16 0v56h160v-56a8 8 0 0 1 16 0M93.66 77.66 120 51.31V144a8 8 0 0 0 16 0V51.31l26.34 26.35a8 8 0 0 0 11.32-11.32l-40-40a8 8 0 0 0-11.32 0l-40 40a8 8 0 0 0 11.32 11.32"/></svg></div><div><strong>ACNH-Manager</strong><span id="brandTitle"></span></div></div>
<section class="card"><header class="head"><h1 id="title"></h1><p id="hint"></p></header><div class="body">
<label class="drop" for="file"><div><div class="upload-icon"><svg viewBox="0 0 256 256"><path d="M224 144v64a8 8 0 0 1-8 8H40a8 8 0 0 1-8-8v-64a8 8 0 0 1 16 0v56h160v-56a8 8 0 0 1 16 0M93.66 77.66 120 51.31V144a8 8 0 0 0 16 0V51.31l26.34 26.35a8 8 0 0 0 11.32-11.32l-40-40a8 8 0 0 0-11.32 0l-40 40a8 8 0 0 0 11.32 11.32"/></svg></div><div class="drop-title" id="chooseTitle"></div><div class="drop-hint" id="chooseHint"></div></div><input id="file" type="file" accept=".zip"></label>
<div id="selected" class="selected"><b id="selectedLabel"></b><span id="fileName"></span></div>
<button id="upload" class="primary" disabled></button>
<div id="progress" class="progress"><div class="progress-head"><span id="uploadingLabel"></span><span id="percent" class="percent">0%</span></div><div class="track"><div id="fill" class="fill"></div></div><div id="bytes" class="bytes"></div></div>
<div id="result" class="result"><div class="result-icon" id="resultIcon"></div><div><strong id="resultTitle"></strong><span id="resultHint"></span></div></div>
</div></section></main>
<script>
const L=)HTML" + labels + R"HTML(;
const $=id=>document.getElementById(id);$("brandTitle").textContent=L.title;$("title").textContent=L.title;$("hint").textContent=L.hint;$("chooseTitle").textContent=L.chooseTitle;$("chooseHint").textContent=L.chooseHint;$("selectedLabel").textContent=L.selected;$("upload").textContent=L.upload;$("uploadingLabel").textContent=L.uploading;
const input=$("file"),button=$("upload"),progress=$("progress"),result=$("result"),selected=$("selected");let sending=false;
input.addEventListener("change",()=>{const f=input.files[0];result.className="result";progress.className="progress";selected.classList.toggle("show",!!f);$("fileName").textContent=f?f.name:"";button.disabled=!f||!f.name.toLowerCase().endsWith(".zip");button.textContent=L.upload});
function bytesText(n){return n>=1048576?(n/1048576).toFixed(1)+" MB":n>=1024?(n/1024).toFixed(1)+" KB":n+" B"}
function hexName(name){let out="";for(const b of new TextEncoder().encode(name))out+=b.toString(16).padStart(2,"0");return out}
button.addEventListener("click",async()=>{const f=input.files[0];if(!f||sending)return;sending=true;button.disabled=true;result.className="result";progress.classList.add("show");let o=0;const nameHex=hexName(f.name);try{while(o<f.size){const x=f.slice(o,o+49152);const r=await fetch("/import/part?offset="+o+(o===0?"&name="+nameHex:""),{method:"POST",body:x});if(!r.ok)throw Error(await r.text());o+=x.size;const p=Math.round(o*100/f.size);$("percent").textContent=p+"%";$("fill").style.width=p+"%";$("bytes").textContent=bytesText(o)+" / "+bytesText(f.size)}const done=await fetch("/import/done",{method:"POST"});if(!done.ok)throw Error(await done.text());progress.className="progress";result.className="result ok show";$("resultIcon").textContent="✓";$("resultTitle").textContent=L.complete;$("resultHint").textContent=L.completeHint;button.textContent=L.chooseFile;button.disabled=false;input.value=""}catch(e){progress.className="progress";result.className="result bad show";$("resultIcon").textContent="!";$("resultTitle").textContent=L.error;$("resultHint").textContent=e.message||L.error;button.textContent=L.upload;button.disabled=false}sending=false});
</script></html>)HTML";
}

}  // namespace acnh_manager::net
