// SPDX-License-Identifier: MIT
"use strict";

const $ = id => document.getElementById(id);
const categories = document.querySelectorAll("[data-kind]");
const pageSize = 40;
let projects = [], current, clips = [], kind = "positive", limit = pageSize;
let job = {}, busy = false, session = null, playback = null, peaks = [];

function status(id, message = "", problem = false) {
  $(id).textContent = message;
  $(id).hidden = !message;
  $(id).classList.toggle("problem", problem);
}

async function api(url, method = "GET", body, headers = {}) {
  let response;
  try {
    response = await fetch("/api/" + url, {
      method, body, headers: {"X-Wake-Studio": "1", ...headers}
    });
  } catch {
    throw new Error("Cannot reach Wake Studio. Check that the launcher is still running.");
  }
  const data = await response.json();
  if (!response.ok) throw new Error(data.error);
  return data;
}

function element(tag, text, className = "") {
  const item = document.createElement(tag);
  item.textContent = text;
  item.className = className;
  return item;
}

function renderControls() {
  const locked = busy || !!session;
  document.querySelectorAll("nav button, #new, #create-first, [data-kind], #device, #enable, #import, .clip button")
    .forEach(button => button.disabled = locked);
  $("record").disabled = busy;
  $("record").classList.toggle("live", !!session);
  $("record-label").textContent = session ? "Stop" : "Record take";
  $("train").disabled = locked || !clips.length || !!job.running;
}

function renderLibrary() {
  $("welcome").hidden = !!current;
  $("workspace").hidden = !current;
  $("projects").replaceChildren(...projects.map(project => {
    const button = element("button", "");
    button.append(element("strong", project.phrase),
      element("span", project.counts.positive + project.counts.negative));
    button.setAttribute("aria-current", String(project === current));
    button.onclick = () => selectProject(project);
    return button;
  }));
  if (current) {
    $("phrase").textContent = current.phrase;
    $("positive").textContent = current.counts.positive;
    $("negative").textContent = current.counts.negative;
    $("download").href = "/api/" + current.id + "/model";
    $("download").hidden = !current.model;
    categories.forEach(button => button.setAttribute("aria-pressed", String(button.dataset.kind === kind)));
    const task = projects.find(p => p.id === job.project);
    const evaluation = job.evaluation && !job.running ? "\n" + job.evaluation : "";
    status("job", task && (task === current || job.running)
      ? task.phrase + " · " + job.count + " samples · " + job.message + evaluation : "", job.success === false);
  }
  renderControls();
}

function stopAudio() {
  if (!playback) return;
  playback.audio.pause();
  playback.button.textContent = "▶";
  playback = null;
}

function clipRow(clip) {
  const url = current.id + "/" + clip.kind + "/" + clip.id;
  const row = element("div", "", "clip");
  const play = element("button", "▶", "play");
  play.setAttribute("aria-label", "Play or stop " + clip.name);
  play.onclick = async () => {
    const wasPlaying = playback?.button === play;
    stopAudio();
    if (wasPlaying) return;
    const audio = new Audio("/api/" + url);
    playback = {audio, button: play};
    play.textContent = "■";
    audio.onended = () => { if (playback?.audio === audio) stopAudio(); };
    try {
      await audio.play();
    } catch {
      if (playback?.audio === audio) {
        stopAudio();
        status("notice", "Couldn't play that sample.", true);
      }
    }
  };
  const remove = element("button", "✕", "remove");
  remove.setAttribute("aria-label", "Delete " + clip.name);
  remove.onclick = async () => {
    if (!confirm("Delete “" + clip.name + "” from this phrase?")) return;
    stopAudio();
    setBusy(true);
    try {
      await api(url, "DELETE");
      clips = clips.filter(item => item !== clip);
      current.counts[kind]--;
      renderSamples();
      status("notice");
    } catch (error) {
      status("notice", error.message, true);
    } finally { setBusy(false); }
  };
  const date = new Date(clip.time);
  row.append(play, element("strong", clip.name),
    element("time", date.toLocaleString([], {dateStyle: "medium", timeStyle: "short"})),
    element("small", "2.4 s"), remove);
  return row;
}

function renderSamples() {
  stopAudio();
  const group = clips.filter(c => c.kind === kind);
  $("empty").hidden = group.length !== 0;
  $("list").replaceChildren(...group.slice(0, limit).map(clipRow));
  $("more").hidden = group.length <= limit;
  renderLibrary();
}

function setBusy(value) {
  busy = value;
  renderControls();
}

function idleCue() {
  $("cue").textContent = kind === "positive" ? "Say “" + current.phrase + "” once per take."
    : "Record similar phrases or room noise without the wake phrase.";
}

function selectKind(value) {
  kind = value;
  limit = pageSize;
  status("notice");
  peaks = [];
  idleCue();
  renderSamples();
  draw();
}

async function selectProject(project) {
  setBusy(true);
  try {
    const data = await api(project.id);
    current = project;
    clips = data.clips;
    for (const type of ["positive", "negative"]) current.counts[type] = clips.filter(c => c.kind === type).length;
    status("error");
    selectKind("positive");
  } catch (error) {
    status("error", error.message, true);
  } finally { setBusy(false); }
}

$("more").onclick = () => { limit += pageSize; renderSamples(); };
categories.forEach(button => button.onclick = () => selectKind(button.dataset.kind));
document.querySelectorAll("[data-close]").forEach(b => b.onclick = () => b.closest("dialog").close());
$("create-first").onclick = $("new").onclick = () => {
  status("name-error");
  $("name").value = "";
  $("new-phrase").showModal();
};
$("phrase-form").onsubmit = async event => {
  event.preventDefault();
  if (busy) return;
  setBusy(true);
  try {
    const added = await api("projects", "POST", $("name").value);
    projects = [...projects.filter(p => p.id !== added.id), added].sort((a,b) => a.phrase.localeCompare(b.phrase));
    $("new-phrase").close();
    await selectProject(added);
  } catch (error) {
    status("name-error", error.message, true);
  } finally { setBusy(false); }
};

// Decode and downmix in the browser. The server sees only 16 kHz PCM.
async function save(buffer, name = "") {
  if (buffer.duration > 30) throw new Error("Trim this clip to 30 seconds or less.");
  const output = new OfflineAudioContext(1, Math.max(1, Math.round(buffer.duration * 16000)), 16000);
  const source = output.createBufferSource();
  source.buffer = buffer;
  source.connect(output.destination);
  source.start();
  const samples = (await output.startRendering()).getChannelData(0);
  const pcm = new DataView(new ArrayBuffer(samples.length * 2));
  for (let i = 0; i < samples.length; i++) {
    pcm.setInt16(i * 2, Math.max(-32768, Math.min(32767, Math.round(samples[i] * 32768))), true);
  }
  const clip = await api(current.id + "/" + kind, "POST", pcm.buffer,
    name ? {"X-Clip-Name": encodeURIComponent(name.slice(0, 128))} : {});
  clips.unshift(clip);
  current.counts[kind]++;
}

async function importFiles(files) {
  if (!files.length || !current || busy || session) return;
  stopAudio();
  setBusy(true);
  const errors = [];
  let saved = 0;
  try {
    const decoder = new OfflineAudioContext(1, 1, 16000);
    for (const [i, file] of files.entries()) {
      status("notice", "Importing " + (i + 1) + " of " + files.length + "…");
      if (file.name.toLowerCase().includes(".env")) {
        errors.push("Skipped a non-audio file.");
        continue;
      }
      try {
        const buffer = await decoder.decodeAudioData(await file.arrayBuffer()).catch(() => {
          throw new Error("Can't decode this file. Try a WAV export.");
        });
        await save(buffer, file.name.replace(/\.[^.]+$/, ""));
        saved++;
      } catch (error) {
        errors.push(file.name + " — " + error.message);
      }
    }
    renderSamples();
    status("notice", ["Imported " + saved + " of " + files.length + " clips.", ...errors].join("\n"), !!errors.length);
  } catch {
    status("notice", "Use a recent browser with Web Audio support.", true);
  } finally { setBusy(false); }
}

$("import").onclick = () => $("files").click();
$("files").onchange = () => {
  importFiles(Array.from($("files").files));
  $("files").value = "";
};
window.ondragover = event => {
  event.preventDefault();
  if (current && !busy && !session) document.body.classList.add("dragging");
};
window.ondragleave = event => { if (!event.relatedTarget) document.body.classList.remove("dragging"); };
window.ondrop = event => {
  event.preventDefault();
  document.body.classList.remove("dragging");
  if (!document.querySelector("dialog[open]")) importFiles(Array.from(event.dataTransfer.files));
};

function draw() {
  const canvas = $("wave");
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w) return;
  canvas.width = w * devicePixelRatio;
  canvas.height = h * devicePixelRatio;
  const ctx = canvas.getContext("2d");
  ctx.scale(devicePixelRatio, devicePixelRatio);
  const step = w / 120;
  for (let i = 0; i < 120; i++) {
    ctx.fillStyle = i < peaks.length ? "#72edc2" : "#576879";
    const height = Math.max(2, Math.sqrt(peaks[i] || 0) * (h - 4));
    ctx.fillRect(i * step, (h - height) / 2, Math.max(1, step * 0.53), height);
  }
}
new ResizeObserver(draw).observe($("wave"));

async function devices() {
  const inputs = (await navigator.mediaDevices.enumerateDevices()).filter(d => d.kind === "audioinput" && d.deviceId);
  const select = $("device");
  const previous = select.value;
  select.replaceChildren(new Option("Default microphone", ""));
  for (const input of inputs) {
    if (input.deviceId !== "default") select.add(new Option(input.label || "Microphone " + select.length, input.deviceId));
  }
  if (inputs.some(d => d.deviceId === previous)) select.value = previous;
  $("enable").hidden = inputs.some(d => d.label);
}

function release(stream) {
  stream?.getTracks().forEach(track => track.stop());
}

function micProblem(error) {
  const message = error.name === "NotAllowedError"
    ? "Allow microphone access in your browser and system privacy settings, or import files."
    : "Can't open this microphone. Check the device or try a different one in a recent browser.";
  status("notice", message, true);
}

$("enable").onclick = async () => {
  setBusy(true);
  let stream;
  try {
    stream = await navigator.mediaDevices.getUserMedia({audio: true});
    await devices();
    status("notice", "Choose a microphone in the menu above.");
  } catch (error) { micProblem(error); }
  finally { release(stream); setBusy(false); $("device").focus(); }
};
navigator.mediaDevices?.addEventListener("devicechange", () => devices().catch(() => {}));

function stopSession() {
  if (!session) return;
  clearTimeout(session.timer);
  session.node?.port.close();
  release(session.stream);
  session.context?.close();
  session = null;
  renderControls();
  idleCue();
}

function scheduleTake(active, delay) {
  $("cue").textContent = "Get ready…";
  active.timer = setTimeout(() => {
    peaks = [];
    draw();
    $("cue").textContent = kind === "positive" ? "Say “" + current.phrase + "” now" : "Record other sounds now";
    active.node.port.postMessage("start");
    active.timer = setTimeout(() => {
      stopSession();
      status("notice", "No microphone input arrived. Check your device and try again.", true);
    }, 5000);
  }, delay);
}

async function receive(active, data) {
  if (active !== session) return;
  if (!data.samples) {
    peaks.push(data.peak);
    draw();
    return;
  }
  clearTimeout(active.timer);
  $("cue").textContent = "Saving…";
  // A finished take belongs to the current phrase even if Stop is pressed while saving.
  setBusy(true);
  try {
    const buffer = active.context.createBuffer(1, data.samples.length, active.context.sampleRate);
    buffer.copyToChannel(data.samples, 0);
    await save(buffer);
    renderSamples();
    status("notice", "Saved " + clips[0].name + ".");
  } catch (error) {
    status("notice", error.message, true);
  } finally {
    setBusy(false);
    if (active === session) {
      if ($("repeat").checked) scheduleTake(active, 1600);
      else stopSession();
    }
  }
}

$("record").onclick = async () => {
  if (session) return stopSession();
  stopAudio();
  status("notice");
  const active = session = {};
  renderControls();
  $("cue").textContent = "Opening microphone…";
  try {
    active.context = new AudioContext();
    const id = $("device").value;
    const stream = await navigator.mediaDevices.getUserMedia({audio: {
      deviceId: id ? {exact: id} : undefined,
      echoCancellation: false, noiseSuppression: false, autoGainControl: false
    }});
    if (active !== session) return release(stream);
    active.stream = stream;
    stream.getAudioTracks()[0].onended = () => {
      if (session === active) {
        stopSession();
        status("notice", "Microphone disconnected.", true);
      }
    };
    await devices();
    await active.context.resume();
    await active.context.audioWorklet.addModule("/capture.js");
    if (active !== session) return;
    active.node = new AudioWorkletNode(active.context, "take-capture", {channelCount: 1, channelCountMode: "explicit"});
    active.node.port.onmessage = event => receive(active, event.data);
    active.context.createMediaStreamSource(stream).connect(active.node).connect(active.context.destination);
    scheduleTake(active, 850);
  } catch (error) {
    if (active === session) {
      stopSession();
      micProblem(error);
    }
  }
};
window.addEventListener("pagehide", stopSession);

async function poll() {
  try {
    job = await api("job");
    if (job.success) projects.find(p => p.id === job.project).model = true;
    renderLibrary();
    if (job.running) setTimeout(poll, 1800);
  } catch (error) { status("error", error.message, true); }
}

function showValidationRule() {
  $("validation-rule").textContent = $("transcription-check").checked
    ? "Each clean test set requires at least 80% detection and at most 1% false candidates. The robot must still confirm each candidate by transcription."
    : "Each clean test set requires at least 75% detection and zero false candidates.";
}
$("transcription-check").onchange = showValidationRule;
$("train").onclick = () => {
  stopAudio();
  $("blend").textContent = "Mix " + current.counts.positive + " wake examples and " + current.counts.negative +
    " other sounds into the training set for “" + current.phrase + "”. Keep the launcher open until training finishes.";
  showValidationRule();
  $("training").showModal();
};
$("training-form").onsubmit = async event => {
  event.preventDefault();
  $("training").close();
  setBusy(true);
  try {
    const option = $("transcription-check").checked ? "+check" : "";
    job = await api(current.id + "/train", "POST", $("language").value + option);
    renderLibrary();
    poll();
  } catch (error) { status("notice", error.message, true); }
  finally { setBusy(false); }
};

async function init() {
  devices().catch(() => {});
  ({projects, job} = await api("projects"));
  if (projects.length) await selectProject(projects[0]);
  else renderLibrary();
  if (job.running) poll();
}
init().catch(error => status("error", error.message, true));
