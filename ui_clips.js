// ui_clips.js — Clip Manager frontend glue (calls native bindings provided by main.cpp)

let clipRecorderPollTimer = null;
const clipThumbnailAttempts = new Set();
const CLIP_SHARE_LINKS_KEY = 'y4hrwareClipShareLinks';

function getClipShareLinks() {
  try { return JSON.parse(localStorage.getItem(CLIP_SHARE_LINKS_KEY) || '{}'); }
  catch (_) { return {}; }
}

function getSharedClipLink(path) {
  return getClipShareLinks()[String(path || '')] || '';
}

function rememberSharedClipLink(path, url) {
  const links = getClipShareLinks();
  links[String(path || '')] = url;
  localStorage.setItem(CLIP_SHARE_LINKS_KEY, JSON.stringify(links));
}

async function handleClipShareAction(clip) {
  const existingUrl = getSharedClipLink(clip?.filename);
  if (existingUrl) {
    await copyClipShareUrl(existingUrl);
    showToast && showToast('Clip link copied.', 'ok');
    return;
  }
  return createClipLink(clip);
}

function clipRecorderReply(value) {
  if (typeof value !== 'string') return value || {};
  try { return JSON.parse(value); } catch (_) { return {success:false,error:value}; }
}

function formatClipRecordingTime(milliseconds) {
  const seconds = Math.max(0, Math.floor(Number(milliseconds || 0) / 1000));
  return `${String(Math.floor(seconds / 60)).padStart(2, '0')}:${String(seconds % 60).padStart(2, '0')}`;
}

function saveReplayRecorderSettings() {
  const fpsValue = Math.max(15, Math.min(240, Math.round(Number(document.getElementById('clipRecorderFps')?.value || 60))));
  const resolution = Number(document.getElementById('clipRecorderQuality')?.value || 1080);
  const settings = {
    seconds: Number(document.getElementById('clipReplaySeconds')?.value || 30),
    fps: fpsValue,
    height: [0,720,1080,1440,2160].includes(resolution) ? resolution : 1080,
    hotkey: Number(document.getElementById('clipReplayHotkey')?.dataset.vk || 121),
    hotkeyLabel: document.getElementById('clipReplayHotkey')?.textContent || 'F10',
    compatibilityMode: !!document.getElementById('clipCompatibilityModeToggle')?.classList.contains('on'),
    debugFrameDump: !!document.getElementById('clipDebugFrameDumpToggle')?.classList.contains('on')
  };
  localStorage.setItem('y4hrwareReplaySettings', JSON.stringify(settings));
}

function toggleClipRecorderSetting(name) {
  const control = document.getElementById(name === 'compatibilityMode'
    ? 'clipCompatibilityModeToggle' : 'clipDebugFrameDumpToggle');
  if (!control) return;
  const enabled = !control.classList.contains('on');
  control.classList.toggle('on', enabled);
  control.textContent = enabled ? 'On' : 'Off';
  saveReplayRecorderSettings();
}

function loadReplayRecorderSettings() {
  let settings = {};
  try { settings = JSON.parse(localStorage.getItem('y4hrwareReplaySettings') || '{}'); } catch (_) {}
  const seconds = document.getElementById('clipReplaySeconds');
  const fps = document.getElementById('clipRecorderFps');
  const resolution = document.getElementById('clipRecorderQuality');
  const hotkey = document.getElementById('clipReplayHotkey');
  const compatibility = document.getElementById('clipCompatibilityModeToggle');
  const debugDump = document.getElementById('clipDebugFrameDumpToggle');
  if (seconds && [15,30].includes(Number(settings.seconds))) seconds.value = String(settings.seconds);
  if (fps && Number(settings.fps) >= 15 && Number(settings.fps) <= 240) fps.value = String(Math.round(Number(settings.fps)));
  if (resolution && [0,720,1080,1440,2160].includes(Number(settings.height))) resolution.value = String(Number(settings.height));
  if (hotkey && Number(settings.hotkey) >= 1 && Number(settings.hotkey) <= 255) {
    hotkey.dataset.vk = String(settings.hotkey);
    hotkey.textContent = settings.hotkeyLabel || 'F10';
  }
  if (compatibility) {
    compatibility.classList.toggle('on', settings.compatibilityMode === true);
    compatibility.textContent = settings.compatibilityMode === true ? 'On' : 'Off';
  }
  if (debugDump) {
    debugDump.classList.toggle('on', settings.debugFrameDump === true);
    debugDump.textContent = settings.debugFrameDump === true ? 'On' : 'Off';
  }
}

async function updateNativeClipRecordingStatus() {
  if (document.hidden) return;
  if (typeof window.nativeClipRecordingStatus !== 'function') return;
  const data = clipRecorderReply(await window.nativeClipRecordingStatus());
  const button = document.getElementById('clipRecorderButton');
  const title = document.getElementById('clipRecorderTitle');
  const status = document.getElementById('clipRecorderStatus');
  const panel = document.getElementById('replayBufferPanel');
  if (!button || !title || !status) return;
  button.disabled = !!data.starting;
  button.textContent = data.starting ? 'Starting...' : data.recording ? 'Turn OFF' : 'Turn ON';
  button.classList.toggle('recording', !!data.recording);
  panel?.classList.toggle('recording', !!data.recording);
  title.textContent = data.starting
    ? 'Starting Replay Buffer'
    : data.recording ? `Replay Buffer ON · ${formatClipRecordingTime(data.elapsedMs)}` : 'Replay Buffer';
  status.textContent = data.error
    ? data.error
    : data.starting
      ? 'Initializing screen capture...'
      : data.recording
      ? `Screen 1 · ${Number(data.width || 0)}×${Number(data.height || 0)} · ${Number(data.fps || document.getElementById('clipRecorderFps')?.value || 60)} FPS · press ${document.getElementById('clipReplayHotkey')?.textContent || 'F10'} to save the previous ${document.getElementById('clipReplaySeconds')?.value || 30}s`
      : 'OFF · Screen 1 · MP4 H.264';
  if (!data.recording && !data.starting && clipRecorderPollTimer) {
    clearInterval(clipRecorderPollTimer);
    clipRecorderPollTimer = null;
  }
}

document.addEventListener('visibilitychange', () => {
  if (!document.hidden && clipRecorderPollTimer) updateNativeClipRecordingStatus();
});

async function toggleNativeClipRecording() {
  if (typeof window.nativeStartClipRecording !== 'function') {
    showToast && showToast('Native recorder is unavailable in this build.', 'error');
    return;
  }
  const current = clipRecorderReply(await window.nativeClipRecordingStatus());
  if (current.starting) {
    showToast && showToast('Replay Buffer is still starting.', 'info');
    return;
  }
  if (current.recording) {
    await window.nativeStopClipRecording();
    await updateNativeClipRecordingStatus();
    showToast && showToast('Replay Buffer turned off.', 'info');
    return;
  }
  const fps = Math.max(15, Math.min(240, Math.round(Number(document.getElementById('clipRecorderFps')?.value || 60))));
  const selectedHeight = Number(document.getElementById('clipRecorderQuality')?.value || 1080);
  const height = [0,720,1080,1440,2160].includes(selectedHeight) ? selectedHeight : 1080;
  const seconds = Number(document.getElementById('clipReplaySeconds')?.value || 30);
  const hotkey = Number(document.getElementById('clipReplayHotkey')?.dataset.vk || 121);
  const compatibilityMode = !!document.getElementById('clipCompatibilityModeToggle')?.classList.contains('on');
  const debugFrameDump = !!document.getElementById('clipDebugFrameDumpToggle')?.classList.contains('on');
  const result = clipRecorderReply(await window.nativeStartClipRecording({
    fps, height, seconds, hotkey, compatibilityMode, debugFrameDump
  }));
  if (!result.success) {
    showToast && showToast(result.error || 'Recording could not start.', 'error');
    return;
  }
  await updateNativeClipRecordingStatus();
  if (clipRecorderPollTimer) clearInterval(clipRecorderPollTimer);
  clipRecorderPollTimer = setInterval(updateNativeClipRecordingStatus, 1000);
  showToast && showToast(`Starting Replay Buffer · ${seconds}s · Screen 1`, 'info');
}

async function triggerReplayClipFromNative() {
  if (typeof window.nativeSaveReplayClip !== 'function') return;
  const button = document.getElementById('clipReplayHotkey');
  if (button) button.disabled = true;
  try {
    const result = clipRecorderReply(await window.nativeSaveReplayClip());
    if (!result.success) throw new Error(result.error || 'Replay could not be saved.');
    setTimeout(refreshClipsList, 250);
  } catch (error) {
    showToast && showToast(error.message || 'Replay could not be saved.', 'error');
  } finally {
    if (button) button.disabled = false;
    updateNativeClipRecordingStatus();
  }
}

function replayKeyLabel(event) {
  if (/^F([1-9]|1[0-2])$/.test(event.key)) return event.key;
  if (/^[a-z0-9]$/i.test(event.key)) return event.key.toUpperCase();
  return null;
}

function captureReplayHotkey() {
  const button = document.getElementById('clipReplayHotkey');
  if (!button) return;
  if (clipRecorderPollTimer) {
    showToast && showToast('Turn Replay Buffer OFF before changing the hotkey.', 'info');
    return;
  }
  button.textContent = 'Press a key…';
  const listener = event => {
    event.preventDefault();
    const label = replayKeyLabel(event);
    if (!label) return;
    const vk = /^F\d+$/.test(label) ? 111 + Number(label.slice(1)) : label.charCodeAt(0);
    button.textContent = label;
    button.dataset.vk = String(vk);
    saveReplayRecorderSettings();
    window.removeEventListener('keydown', listener, true);
    showToast && showToast(`Replay hotkey set to ${label}.`, 'ok');
  };
  window.addEventListener('keydown', listener, true);
}

setTimeout(loadReplayRecorderSettings, 0);

async function refreshClipsList() {
  const container = document.getElementById('clipsList');
  container.innerHTML = '<div class="flags-empty">Loading clips…</div>';
  if (typeof window.nativeListClips !== 'function') {
    container.innerHTML = '<div class="flags-empty">Clip Manager requires running inside the Y4hrware app.</div>';
    return;
  }

  try {
    const raw = await window.nativeListClips();
    console.debug('nativeListClips raw:', raw);

    let folders = [];
    if (!raw) {
      folders = [];
    } else if (typeof raw === 'object') {
      // some runtimes may already return a JS object
      folders = raw;
    } else {
      try {
        folders = JSON.parse(raw);
      } catch (parseErr) {
        console.error('Failed to parse nativeListClips response:', parseErr, 'raw:', raw);
        container.innerHTML = '<div class="flags-empty">Error parsing clips list (check logs).</div>';
        return;
      }
    }

    if (!Array.isArray(folders) || folders.length === 0) {
      container.innerHTML = '<div class="flags-empty">No clips found. Import a folder or a clip to get started.</div>';
      return;
    }

    container.innerHTML = '';
    let fallbackThumbnailBudget = 1;
    for (const folder of folders) {
      const folderCard = document.createElement('div');
      folderCard.className = 'card clip-folder-card';

      const header = document.createElement('div');
      header.className = 'clip-folder-header';
      header.style.display = 'flex';
      header.style.justifyContent = 'space-between';
      header.style.alignItems = 'center';
      header.style.marginBottom = '8px';

      const title = document.createElement('div');
      title.innerHTML = '<strong>' + escapeHtml(folder.folder) + '</strong> <div style="font-size:12px; color:var(--text-faint);">' + (folder.clips?.length||0) + ' clips</div>';

      const actions = document.createElement('div');
      actions.style.display = 'flex'; actions.style.gap = '8px';

      const openBtn = document.createElement('button');
      openBtn.className = 'action-btn';
      openBtn.textContent = 'Open';
      openBtn.onclick = () => openClipFolder(folder.folder);

      // collapse/expand toggle
      const toggleBtn = document.createElement('button');
      toggleBtn.className = 'fold-toggle';
      toggleBtn.innerHTML = '▾';
      toggleBtn.title = 'Collapse/expand';
 
      actions.appendChild(openBtn);
      // put the collapse arrow at the far right by appending it after openBtn and flex order will handle it
      actions.appendChild(toggleBtn);

      header.appendChild(title);
      header.appendChild(actions);
      folderCard.appendChild(header);

      const grid = document.createElement('div');
      grid.className = 'clip-grid';

      // wire collapse/expand toggle from header if present
      (function(){
        const btn = toggleBtn;
        let expanded = true;
        btn.onclick = () => {
          expanded = !expanded;
          grid.style.display = expanded ? 'grid' : 'none';
          btn.textContent = expanded ? '▾' : '▸';
        };
        // ensure the toggle looks icon-only and sits at the far right
        toggleBtn.setAttribute('aria-label','Collapse/expand');
        toggleBtn.classList.add('fold-toggle');
      })();

      if (Array.isArray(folder.clips) && folder.clips.length) {
        for (const clip of folder.clips) {
                // tile wrapper
                const thumb = document.createElement('div');
                thumb.className = 'clip-thumb';
                thumb.style.height = 'auto';
          thumb.style.borderRadius = '8px';
                thumb.style.overflow = 'hidden';
                thumb.style.background = 'rgba(0,0,0,0.08)';
                thumb.style.display = 'flex';
                thumb.style.flexDirection = 'column';
                thumb.style.cursor = 'pointer';

                // cover image (try to generate a thumbnail lazily)
                const coverImg = document.createElement('img');
                coverImg.className = 'clip-cover';
                coverImg.alt = clip.name || '';
                // placeholder background while generating
                coverImg.style.background = 'linear-gradient(180deg, rgba(0,0,0,0.18), rgba(0,0,0,0.36))';
                // If native thumbnail available from nativeListClips, use it immediately
                if (clip.thumbnail) {
                  try { coverImg.src = clip.thumbnail; coverImg.style.display = ''; } catch(e) { coverImg.src = ''; }
                } else {
                  coverImg.src = '';
                  coverImg.style.display = 'none';
                }

                // container for meta row
                const meta = document.createElement('div');
                meta.className = 'clip-meta';
                meta.style.display = 'flex';
                meta.style.justifyContent = 'space-between';
                meta.style.alignItems = 'center';

                const filename = document.createElement('div');
                filename.className = 'clip-filename';
                filename.style.fontSize = '13px';
                filename.style.color = 'var(--text-main)';
                filename.style.whiteSpace = 'nowrap';
                filename.style.overflow = 'hidden';
                filename.style.textOverflow = 'ellipsis';
                filename.style.maxWidth = '110px';
                filename.textContent = clip.name;

                const rowRight = document.createElement('div');
                rowRight.style.display = 'flex';
                rowRight.style.gap = '6px';
                rowRight.style.alignItems = 'center';

                const play = document.createElement('button');
                play.className = 'preset-btn';
                play.textContent = 'Play';
                play.onclick = (e) => { e.stopPropagation(); playClip(clip.filename); };

                const share = document.createElement('button');
                share.className = 'preset-btn';
                const existingShareUrl = getSharedClipLink(clip.filename);
                share.textContent = existingShareUrl ? 'Copy link' : 'Share';
                share.title = existingShareUrl ? 'Copy the existing public link' : 'Create a public link';
                share.onclick = (e) => { e.stopPropagation(); handleClipShareAction(clip); };

                const more = document.createElement('button');
                more.className = 'preset-btn three-dots-small';
                more.textContent = '⋯';
                more.title = 'Actions';
                more.onclick = (e) => { e.stopPropagation(); showFloatingContextMenu(clip, folder.folder, e.pageX, e.pageY); };

                rowRight.appendChild(play);
                rowRight.appendChild(share);
                rowRight.appendChild(more);

                meta.appendChild(filename);
                meta.appendChild(rowRight);

                const coverWrap = document.createElement('div');
                coverWrap.className = 'clip-cover-wrap';
                coverWrap.appendChild(coverImg);
                thumb.appendChild(coverWrap);
                thumb.appendChild(meta);

                // make clip draggable so it can be moved between folders
                thumb.draggable = true;
                thumb.dataset.clipPath = clip.filename;
                thumb.addEventListener('dragstart', (e) => {
                  try { e.dataTransfer.setData('text/plain', clip.filename); }
                  catch(e) { /* ignore */ }
                  thumb.style.opacity = '0.6';
                });
                thumb.addEventListener('dragend', () => { thumb.style.opacity = ''; });

                // clicking on thumbnail opens player
                thumb.addEventListener('click', () => playClip(clip.filename));

                grid.appendChild(thumb);

                // try to lazily generate a thumbnail from the clip (works when file:// access allowed)
                if (!clip.thumbnail && fallbackThumbnailBudget > 0 && !clipThumbnailAttempts.has(clip.filename)) {
                  fallbackThumbnailBudget--;
                  clipThumbnailAttempts.add(clip.filename);
                  (function(p, img){
                    if (!p) return;
                    try {
                      let url = String(p);
                      if (url && !url.startsWith('file://')) {
                        if (/^[a-zA-Z]:\\/.test(url)) url = 'file:///' + url.replace(/\\/g, '/');
                      }

                      // hide image until we have a real thumbnail to avoid broken-image icon
                      img.style.display = 'none';

                      const vid = document.createElement('video');
                      vid.preload = 'metadata';
                      vid.muted = true;
                      vid.src = url;
                      vid.crossOrigin = 'anonymous';

                      let captured = false;

                      const cleanup = () => {
                        try { vid.pause(); } catch(e){}
                        try { vid.src = ''; } catch(e){}
                        try { vid.remove(); } catch(e){}
                      };

                      const onError = () => { cleanup(); /* leave placeholder hidden */ };

                      const captureFrame = () => {
                        try {
                          if (!vid.videoWidth || !vid.videoHeight) return;
                          const canvas = document.createElement('canvas');
                          canvas.width = vid.videoWidth;
                          canvas.height = vid.videoHeight;
                          const ctx = canvas.getContext('2d');
                          ctx.drawImage(vid, 0, 0, canvas.width, canvas.height);
                          const data = canvas.toDataURL('image/jpeg', 0.75);
                          if (data && data.length > 100) {
                            img.src = data;
                            img.style.display = '';
                            captured = true;
                          }
                        } catch (e) { /* ignore */ }
                        cleanup();
                      };

                      const onLoadedMeta = () => {
                        // prefer to wait until we can seek a bit into the video
                        const target = Math.min(0.75, (vid.duration || 1) / 4);
                        const onSeek = () => { try { captureFrame(); } finally { vid.removeEventListener('seeked', onSeek); } };
                        vid.addEventListener('seeked', onSeek);
                        try { vid.currentTime = target; } catch (e) { /* some streams disallow seeking */ setTimeout(captureFrame, 200); }
                        // safety fallback: if not captured within 2s, try capture anyway
                        setTimeout(() => { if (!captured) captureFrame(); }, 2000);
                      };

                      vid.addEventListener('loadedmetadata', onLoadedMeta);
                      vid.addEventListener('error', onError);

                    } catch (e) { /* ignore */ }
                    // final safety: if nothing captured after 3s, ensure image stays hidden
                    setTimeout(() => { try { if (!img.src) img.style.display = 'none'; } catch(e){} }, 3000);
                  })(clip.filename, coverImg);
                }
              }
      } else {
        const empty = document.createElement('div');
        empty.className = 'flags-empty';
        empty.textContent = 'No clips in this folder.';
        grid.appendChild(empty);
      }

      folderCard.appendChild(grid);

      // allow folder to accept drops of clip tiles to move clips between folders
      folderCard.addEventListener('dragover', (e) => { e.preventDefault(); folderCard.classList.add('draggable-over'); });
      folderCard.addEventListener('dragleave', (e) => { folderCard.classList.remove('draggable-over'); });
      folderCard.addEventListener('drop', async (e) => {
        e.preventDefault(); folderCard.classList.remove('draggable-over');
        const srcPath = (e.dataTransfer && (e.dataTransfer.getData('text/plain') || e.dataTransfer.getData('text')) ) || '';
        if (!srcPath) { showToast && showToast('No clip path found on drop', 'error'); return; }
        try {
          if (typeof window.nativeMoveClip === 'function') {
            await window.nativeMoveClip({ path: srcPath, destFolder: folder.folder });
          } else if (typeof window.nativeImportClip === 'function' && typeof window.nativeDeleteClip === 'function') {
            // fallback: copy into target folder then delete original
            await window.nativeImportClip({ path: srcPath, destFolder: folder.folder });
            await window.nativeDeleteClip({ path: srcPath });
          } else {
            showToast && showToast('Move requires a newer app build (nativeMoveClip)', 'error');
            return;
          }
          showToast && showToast('Moved clip', 'success');
          setTimeout(refreshClipsList, 400);
        } catch (err) {
          console.error('Error moving clip', err);
          showToast && showToast('Error moving clip', 'error');
        }
      });

      container.appendChild(folderCard);
    }
  } catch (e) {
    container.innerHTML = '<div class="flags-empty">Error loading clips.</div>';
    console.error(e);
  }
}

function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, function (c) { return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]; });
}

async function openClipsFolder(){
  if (typeof window.nativeOpenClipsFolder === 'function') {
    await window.nativeOpenClipsFolder();
  } else {
    alert('Open folder requires running inside the app.');
  }
}

async function openClipFolder(folderName){
  // try to open by creating a temporary action: call nativeOpenClipsFolder (user can browse)
  await openClipsFolder();
}

function parseNativeReply(value) {
  if (value && typeof value === 'object') return value;
  try { return value ? JSON.parse(value) : null; } catch (_) { return null; }
}

async function waitForClipImport(jobId) {
  while (true) {
    await new Promise(resolve => setTimeout(resolve, 250));
    const status = parseNativeReply(await window.nativeClipImportStatus({ jobId }));
    if (!status || !status.success) throw new Error((status && status.error) || 'Unable to read import status');
    if (status.finished) {
      if (status.failed) throw new Error(status.message || 'Import failed');
      return status;
    }
  }
}

async function importClipPaths(paths, destination) {
  if (!Array.isArray(paths) || paths.length === 0) return;
  const status = document.createElement('div');
  status.className = 'clips-import-status';
  status.textContent = `Importing 0 / ${paths.length}…`;
  const list = document.getElementById('clipsList');
  if (list) list.prepend(status);
  let completed = 0;
  try {
    for (const path of paths) {
      const started = parseNativeReply(await window.nativeStartClipImport({ path, destFolder: destination }));
      if (!started || !started.success) throw new Error((started && started.error) || 'Unable to start import');
      status.textContent = `Importing ${completed + 1} / ${paths.length}…`;
      await waitForClipImport(started.jobId);
      completed++;
    }
    showToast && showToast(`${completed} import${completed > 1 ? 's' : ''} completed`, 'success');
  } catch (error) {
    console.error('Clip import failed', error);
    showToast && showToast(error.message || 'Import failed', 'error');
  } finally {
    status.remove();
    await refreshClipsList();
  }
}

async function pickAndImportClips(mode) {
  if (typeof window.nativePickClips !== 'function') {
    const fallback = mode === 'folder' ? 'clipsImportInputDir' : 'clipsImportFiles';
    document.getElementById(fallback).click();
    return;
  }
  try {
    const picked = parseNativeReply(await window.nativePickClips({ mode }));
    if (!Array.isArray(picked) || picked.length === 0) return;
    await chooseImportTargetAndImport(picked);
  } catch (error) {
    console.error('Native clip picker failed', error);
    showToast && showToast('Unable to open the clip picker', 'error');
  }
}

async function handleClipsImport(ev){
  const files = ev.target.files;
  if (!files || files.length === 0) return;
  // Collect native paths where available
  const paths = [];
  const fileObjs = [];
  for (let i = 0; i < files.length; i++) {
    const f = files[i];
    fileObjs.push(f);
    // Some embedded webviews expose a .path property containing the native path
    if (f.path) paths.push(f.path);
    // webkitRelativePath if directory mode — use that as info but not a native path
  }

  if (paths.length > 0) {
    // Ask user to pick destination folder, then import using native file paths
    if (typeof window.nativeImportClip === 'function') {
      await chooseImportTargetAndImport(paths);
    } else {
      showToast && showToast('Import requires running inside the app to accept OS file paths', 'info');
    }
    setTimeout(refreshClipsList, 700);
    return;
  }

  // No native file paths available: fall back to uploading the file data as base64 to the native importer
  if (typeof window.nativeImportClipFromBase64 !== 'function') {
    showToast && showToast('Selected files are not available as native paths. Drag & drop is recommended, or use a newer app build supporting file uploads.', 'info');
    return;
  }

  // Ask for destination folder using the same UI as chooseImportTargetAndImport but returning a Promise
  const chosen = await (async function chooseDest(){
    try {
      let raw = null;
      try { raw = await window.nativeListClips(); } catch(e) { raw = null; }
      let folders = [];
      if (raw) {
        try { folders = (typeof raw === 'string') ? JSON.parse(raw) : raw; } catch(e){ folders = []; }
      }
      const folderNames = Array.isArray(folders) ? folders.map(f=>f.folder) : [];
      return await new Promise((resolve) => {
        openCustomModal('Import — choose destination folder', [{ placeholder: 'Destination folder' }], (vals) => {
          const selVal = (vals && vals[0]) ? String(vals[0]).trim() : '';
          const newVal = (vals && typeof vals[1] !== 'undefined') ? String(vals[1]).trim() : '';
          let chosen = selVal;
          if (selVal === '__NEW_FOLDER__') {
            if (!newVal) { showToast && showToast('Please enter a new folder name', 'error'); return; }
            chosen = newVal;
          }
          if (!chosen) { showToast && showToast('Import cancelled: no folder chosen','error'); resolve(null); return; }
          resolve(chosen);
        });

        // Replace modal inputs with a select element
        const container = document.getElementById('modalInputs');
        if (!container) return resolve(null);
        container.innerHTML = '';
        const sel = document.createElement('select');
        sel.className = 'modal-input';
        sel.style.width = '100%';
        sel.style.padding = '8px 10px';
        sel.style.borderRadius = '6px';
        sel.style.background = 'rgba(0,0,0,0.36)';
        sel.style.color = '#fff';
        const optNew = document.createElement('option'); optNew.value = '__NEW_FOLDER__'; optNew.textContent = 'Create new folder...'; sel.appendChild(optNew);
        for (const n of folderNames) { const o = document.createElement('option'); o.value = n; o.textContent = n; sel.appendChild(o); }
        if (folderNames.length === 0) { const o = document.createElement('option'); o.value = 'Imported'; o.textContent = 'Imported'; sel.appendChild(o); }
        container.appendChild(sel);
        const newInput = document.createElement('input'); newInput.className = 'modal-input'; newInput.placeholder = 'New folder name (if creating)'; newInput.style.display = 'none'; container.appendChild(newInput);
        sel.addEventListener('change', () => { if (sel.value === '__NEW_FOLDER__') newInput.style.display = ''; else newInput.style.display = 'none'; });
      });
    } catch (e) { console.error(e); return null; }
  })();

  if (!chosen) return;

  // For each File, read as base64 and send to nativeImportClipFromBase64
  for (let i = 0; i < fileObjs.length; i++) {
    const f = fileObjs[i];
    try {
      const b64 = await new Promise((resolve, reject) => {
        const r = new FileReader();
        r.onload = () => {
          const dataUrl = r.result;
          // dataUrl like data:video/mp4;base64,AAAA
          const comma = dataUrl.indexOf(',');
          if (comma === -1) return resolve('');
          resolve(dataUrl.substring(comma+1));
        };
        r.onerror = (e) => reject(e);
        r.readAsDataURL(f);
      });
      if (!b64) continue;
      await window.nativeImportClipFromBase64({ name: f.name, data: b64, destFolder: chosen });
    } catch (e) { console.error('upload import error', e); }
  }

  setTimeout(refreshClipsList, 900);
}

async function createNewClipFolder(){
  if (typeof window.openCustomModal !== 'function') {
    const name = prompt('New folder name');
    if (!name) return;
    if (typeof window.nativeCreateClipFolder !== 'function') { alert('Creating folder requires running inside the app.'); return; }
    const res = await window.nativeCreateClipFolder({ name });
    try { const obj = typeof res === 'string' ? JSON.parse(res) : res; if (obj && obj.success) refreshClipsList(); else alert('Error creating folder'); } catch { refreshClipsList(); }
    return;
  }

  openCustomModal('Create New Folder', [{ placeholder: 'Folder name' }], async (vals) => {
    const name = (vals && vals[0]) ? String(vals[0]).trim() : '';
    if (!name) return;
    if (typeof window.nativeCreateClipFolder !== 'function') { showToast && showToast('Creating folder requires running inside the app.','error'); return; }
    try {
      const res = await window.nativeCreateClipFolder({ name });
      try { const obj = (typeof res === 'string' ? JSON.parse(res) : res); if (obj && obj.success) { refreshClipsList(); closeCustomModal(); } else { showToast && showToast('Error creating folder','error'); } } catch (e) { refreshClipsList(); closeCustomModal(); }
    } catch (e) {
      console.error('createNewClipFolder error', e);
      showToast && showToast('Error creating folder','error');
    }
  });
}

function playClip(path){
  // in-app player: populate the existing custom modal with a video element
  try {
    const container = document.getElementById('modalInputs');
    if (!container) { // fallback to native open
      if (typeof window.nativeOpenUrl === 'function') window.nativeOpenUrl(path);
      else alert('Play requires running inside the app.');
      return;
    }

    document.getElementById('modalTitle').textContent = 'Preview — ' + (path ? path.split(/[\\\/]/).pop() : 'Clip');
    container.innerHTML = '';

    const videoWrap = document.createElement('div');
    videoWrap.style.display = 'flex';
    videoWrap.style.flexDirection = 'column';
    videoWrap.style.gap = '8px';
    videoWrap.style.alignItems = 'stretch';

    const video = document.createElement('video');
    video.id = 'clipPlayerVideo';
    video.controls = true;
    video.style.width = '100%';
    video.style.maxHeight = '60vh';
    video.style.background = '#000';
    video.autoplay = false;

    // Use a file:// URL where possible. Try to coerce if given JSON/string
    let p = path;
    try { if (typeof p === 'string') { p = p.replace(/^"|"$/g, ''); } } catch(e){}
    if (p && !p.startsWith('file://')) {
      // On Windows, ensure path has the correct prefix
      if (/^[a-zA-Z]:\\/.test(p)) p = 'file:///' + p.replace(/\\/g, '/');
    }
    video.src = p;

    // playback speed selector + simple footer
    const controlsRow = document.createElement('div');
    controlsRow.style.display = 'flex';
    controlsRow.style.justifyContent = 'space-between';
    controlsRow.style.alignItems = 'center';

    const speedSel = document.createElement('select');
    ['0.5','0.75','1','1.25','1.5','2'].forEach(s => {
      const o = document.createElement('option'); o.value = s; o.textContent = s + '×'; if (s === '1') o.selected = true; speedSel.appendChild(o);
    });
    speedSel.addEventListener('change', () => { video.playbackRate = Number(speedSel.value); });

    const hint = document.createElement('div');
    hint.style.fontSize = '12px';
    hint.style.color = 'var(--text-faint)';
    hint.textContent = 'K = play/pause — J/L to seek';

    controlsRow.appendChild(speedSel);
    controlsRow.appendChild(hint);

    videoWrap.appendChild(video);
    videoWrap.appendChild(controlsRow);
    container.appendChild(videoWrap);

    // ensure confirm button hidden for preview-only
    const confirmBtn = document.getElementById('modalConfirmBtn');
    if (confirmBtn) confirmBtn.style.display = 'none';
    document.getElementById('customModal').classList.remove('hidden');

    // keyboard shortcuts
    const keyHandler = (e) => {
      if (!document.getElementById('customModal') || document.getElementById('customModal').classList.contains('hidden')) return;
      if (e.key === 'k' || e.key === 'K') { e.preventDefault(); if (video.paused) video.play(); else video.pause(); }
      if (e.key === 'l' || e.key === 'L') { video.currentTime = Math.min(video.duration || Infinity, video.currentTime + 5); }
      if (e.key === 'j' || e.key === 'J') { video.currentTime = Math.max(0, video.currentTime - 5); }
    };
    document.addEventListener('keydown', keyHandler);

    // cleanup when modal closed
    const observer = new MutationObserver(() => {
      const modal = document.getElementById('customModal');
      if (!modal || modal.classList.contains('hidden')) {
        try { document.removeEventListener('keydown', keyHandler); } catch(e){}
        try { observer.disconnect(); } catch(e){}
        // pause and cleanup video playback so audio doesn't keep playing after modal closed
        try { if (video && !video.paused) video.pause(); } catch(e){}
        try { if (video) { video.src = ''; } } catch(e){}
        if (confirmBtn) confirmBtn.style.display = '';
      }
    });
    observer.observe(document.getElementById('customModal'), { attributes: true, attributeFilter: ['class'] });

  } catch (e) {
    console.error('playClip error', e);
    if (typeof window.nativeOpenUrl === 'function') window.nativeOpenUrl(path);
    else alert('Play requires running inside the app.');
  }
}

function copyClipShareUrl(url) {
  if (navigator.clipboard?.writeText) return navigator.clipboard.writeText(url);
  const input = document.createElement('textarea');
  input.value = url;
  input.style.position = 'fixed';
  input.style.opacity = '0';
  document.body.appendChild(input);
  input.select();
  document.execCommand('copy');
  input.remove();
  return Promise.resolve();
}

async function createClipLink(clip) {
  if (typeof window.nativeStartClipShare !== 'function' || typeof window.nativeClipShareStatus !== 'function') {
    showToast && showToast('Clip sharing requires the latest Y4hrware build.', 'error');
    return;
  }
  if (!clip?.filename || !Number(clip.size)) {
    showToast && showToast('Unable to read this clip size. Refresh Clip Manager.', 'error');
    return;
  }
  const modal = document.getElementById('customModal');
  const container = document.getElementById('modalInputs');
  const confirmBtn = document.getElementById('modalConfirmBtn');
  document.getElementById('modalTitle').textContent = 'Create public link';
  container.innerHTML = `
    <div style="display:flex;flex-direction:column;gap:12px">
      <div style="font-size:13px;color:var(--text-muted)">Uploading <strong style="color:var(--text-main)">${escapeHtml(clip.name || 'clip')}</strong> to Cloudinary. Anyone with the final link can view the clip.</div>
      <div style="height:8px;border-radius:999px;background:rgba(255,255,255,.08);overflow:hidden">
        <div id="clipShareProgressBar" style="width:0%;height:100%;background:var(--accent);transition:width .2s ease"></div>
      </div>
      <div id="clipShareProgressText" style="font-size:12px;color:var(--text-faint)">Requesting secure upload…</div>
    </div>`;
  if (confirmBtn) confirmBtn.style.display = 'none';
  modal.classList.remove('hidden');

  try {
    const signatureResponse = await fetch(LICENSE_SERVER_URL.replace(/\/$/, '') + '/api/clips/upload-signature', {
      method: 'POST',
      headers: licenseAuthHeaders(),
      body: JSON.stringify({ filename: clip.name, size: Number(clip.size) })
    });
    const signature = await signatureResponse.json().catch(() => ({}));
    if (!signatureResponse.ok) throw new Error(signature.error || 'Unable to authorize clip upload.');

    const started = clipRecorderReply(await window.nativeStartClipShare({
      path: clip.filename,
      cloudName: signature.cloudName,
      apiKey: signature.apiKey,
      publicId: signature.publicId,
      timestamp: String(signature.timestamp),
      signature: signature.signature
    }));
    if (!started.success || !started.jobId) throw new Error(started.error || 'Unable to start clip upload.');

    let result;
    do {
      await new Promise(resolve => setTimeout(resolve, 500));
      result = clipRecorderReply(await window.nativeClipShareStatus({ jobId: started.jobId }));
      if (!result.success) throw new Error(result.error || 'Unable to read upload status.');
      const progress = Math.max(0, Math.min(100, Number(result.progress || 0)));
      const bar = document.getElementById('clipShareProgressBar');
      const text = document.getElementById('clipShareProgressText');
      if (bar) bar.style.width = progress + '%';
      if (text) text.textContent = `Uploading… ${progress}%`;
    } while (!result.finished);

    if (result.failed || !result.url) throw new Error(result.message || 'Cloudinary upload failed.');
    const registrationResponse = await fetch(LICENSE_SERVER_URL.replace(/\/$/, '') + '/api/clips/register', {
      method: 'POST',
      headers: licenseAuthHeaders(),
      body: JSON.stringify({ publicId: signature.publicId, filename: clip.name })
    });
    const registration = await registrationResponse.json().catch(() => ({}));
    if (!registrationResponse.ok || !registration.url) {
      throw new Error(registration.error || 'Unable to create the Y4hrware share page.');
    }
    const shareUrl = registration.url;
    rememberSharedClipLink(clip.filename, shareUrl);
    await copyClipShareUrl(shareUrl).catch(() => {});
    container.innerHTML = `
      <div style="display:flex;flex-direction:column;gap:12px">
        <div style="font-size:13px;color:var(--green)">Public link created and copied.</div>
        <input id="clipShareResultUrl" class="modal-input" value="${escapeHtml(shareUrl)}" readonly>
        <div class="clip-share-actions">
          <button id="clipShareCopyBtn" class="clip-share-action primary" type="button">
            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><rect x="9" y="9" width="11" height="11" rx="2"/><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"/></svg>
            <span>Copy link</span>
          </button>
          <button id="clipShareOpenBtn" class="clip-share-action secondary" type="button">
            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M15 3h6v6"/><path d="M10 14 21 3"/><path d="M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6"/></svg>
            <span>Open link</span>
          </button>
        </div>
        <div style="font-size:11px;color:var(--text-faint)">Hosted by Cloudinary. Anyone with this link can access the clip.</div>
      </div>`;
    document.getElementById('clipShareCopyBtn')?.addEventListener('click', () => {
      copyClipShareUrl(shareUrl).then(() => showToast && showToast('Link copied.', 'ok'));
    });
    document.getElementById('clipShareOpenBtn')?.addEventListener('click', () => {
      if (typeof window.nativeOpenUrl === 'function') window.nativeOpenUrl(shareUrl);
      else window.open(shareUrl, '_blank');
    });
    refreshClipsList();
    showToast && showToast('Clip link created and copied.', 'ok');
  } catch (error) {
    container.innerHTML = `<div style="color:var(--red);font-size:13px">${escapeHtml(error.message || 'Unable to create clip link.')}</div>`;
    showToast && showToast(error.message || 'Unable to create clip link.', 'error');
  }
}

function showClipContextMenu(clip, folder){
  // Use the in-app modal to offer actions instead of native prompt dialogs
  const container = document.getElementById('modalInputs');
  if (!container) {
    // fallback
    const choice = prompt('Actions for "' + clip.name + '\n1) Rename\n2) Delete\n3) Reveal in folder\nEnter 1/2/3');
    if (!choice) return;
    if (choice === '1') { const newName = prompt('New name', clip.name); if (!newName) return; alert('Renaming will be available in the next update.'); }
    else if (choice === '2') { if (typeof window.nativeDeleteClip === 'function') { window.nativeDeleteClip({ path: clip.filename }); setTimeout(refreshClipsList, 400); } else alert('Delete requires running inside the app.'); }
    else if (choice === '3') { if (typeof window.nativeOpenClipsFolder === 'function') { window.nativeOpenClipsFolder(); } else alert('Open folder requires running inside the app.'); }
    return;
  }

  document.getElementById('modalTitle').textContent = 'Actions — ' + (clip.name || 'Clip');
  container.innerHTML = '';

  const btnRow = document.createElement('div');
  btnRow.style.display = 'flex';
  btnRow.style.flexDirection = 'column';
  btnRow.style.gap = '8px';

  const makeBtn = (label, handler, kind='primary') => {
    const b = document.createElement('button');
    b.className = kind === 'danger' ? 'btn-clear' : 'btn';
    b.textContent = label;
    b.style.justifyContent = 'flex-start';
    b.addEventListener('click', async (e) => { e.stopPropagation(); try { await handler(); } catch (err) { console.error(err); } });
    return b;
  };

  // Play
  btnRow.appendChild(makeBtn('Play', () => { playClip(clip.filename); }));
  btnRow.appendChild(makeBtn(getSharedClipLink(clip.filename) ? 'Copy link' : 'Create link', () => handleClipShareAction(clip)));

  // Rename
  btnRow.appendChild(makeBtn('Rename', () => {
    openCustomModal('Rename Clip', [{ placeholder: 'New name', value: clip.name }], async (vals) => {
      const newName = (vals && vals[0]) ? String(vals[0]).trim() : '';
      if (!newName) return;
      if (typeof window.nativeRenameClip === 'function') {
        await window.nativeRenameClip({ path: clip.filename, name: newName });
        refreshClipsList();
        closeCustomModal();
      } else {
        showToast && showToast('Rename requires a newer app build.', 'error');
      }
    });
  }));

  // Delete
  btnRow.appendChild(makeBtn('Delete', async () => {
    openCustomModal('Confirm Delete', [{ placeholder: 'Type DELETE to confirm' }], async (vals) => {
      const v = (vals && vals[0]) ? String(vals[0]).trim() : '';
      if (v !== 'DELETE') { showToast && showToast('Type DELETE to confirm', 'error'); return; }
      if (typeof window.nativeDeleteClip === 'function') {
        await window.nativeDeleteClip({ path: clip.filename });
        refreshClipsList();
        closeCustomModal();
      } else {
        showToast && showToast('Delete requires running inside the app.','error');
      }
    });
  }, 'danger'));

  // Reveal in folder
  btnRow.appendChild(makeBtn('Reveal in folder', async () => {
    if (typeof window.nativeOpenClipsFolder === 'function') {
      await window.nativeOpenClipsFolder();
    } else showToast && showToast('Open folder requires running inside the app.','error');
  }));

  container.appendChild(btnRow);
  const confirmBtn = document.getElementById('modalConfirmBtn');
  // keep the global Confirm button visible so forms can use it; our actions use the modal buttons below
  if (confirmBtn) confirmBtn.style.display = '';
  document.getElementById('customModal').classList.remove('hidden');
}

// Floating context menu (appears near the click) — removes the modal usage for the three-dots menu
function showFloatingContextMenu(clip, folder, x = 100, y = 100) {
  // remove any existing menu
  const existing = document.getElementById('clipsFloatingMenu');
  if (existing) existing.remove();
  const menu = document.createElement('div');
  menu.id = 'clipsFloatingMenu';
  menu.style.position = 'fixed';
  menu.style.left = (x + 6) + 'px';
  menu.style.top = (y + 6) + 'px';
  menu.style.background = 'rgba(12,12,12,0.96)';
  menu.style.border = '1px solid rgba(255,255,255,0.06)';
  menu.style.borderRadius = '8px';
  menu.style.padding = '8px';
  menu.style.zIndex = 12000;
  menu.style.minWidth = '160px';
  menu.style.boxShadow = '0 8px 28px rgba(0,0,0,0.6)';

  const makeItem = (label, handler, kind) => {
    const it = document.createElement('div');
    it.textContent = label;
    it.style.padding = '8px 10px';
    it.style.cursor = 'pointer';
    it.style.color = kind === 'danger' ? 'var(--red)' : 'var(--text-main)';
    it.addEventListener('click', async (e) => { e.stopPropagation(); try { await handler(); } catch(err) { console.error(err); } finally { menu.remove(); } });
    it.addEventListener('mouseenter', () => { it.style.background = 'rgba(255,255,255,0.02)'; });
    it.addEventListener('mouseleave', () => { it.style.background = ''; });
    return it;
  };

  menu.appendChild(makeItem('Play', () => playClip(clip.filename)));
  menu.appendChild(makeItem(getSharedClipLink(clip.filename) ? 'Copy link' : 'Create link', () => handleClipShareAction(clip)));
  menu.appendChild(makeItem('Rename', async () => {
    openCustomModal('Rename Clip', [{ placeholder: 'New name', value: clip.name }], async (vals) => {
      const newName = (vals && vals[0]) ? String(vals[0]).trim() : '';
      if (!newName) return;
      if (typeof window.nativeRenameClip === 'function') {
        await window.nativeRenameClip({ path: clip.filename, name: newName });
        refreshClipsList();
        closeCustomModal();
      } else {
        showToast && showToast('Rename requires a newer app build.', 'error');
      }
    });
  }));

  menu.appendChild(makeItem('Delete', async () => {
    // confirmation via modal confirm button
    openCustomModal('Confirm Delete', [{ placeholder: 'Type DELETE to confirm' }], async (vals) => {
      const v = (vals && vals[0]) ? String(vals[0]).trim() : '';
      if (v !== 'DELETE') { showToast && showToast('Type DELETE to confirm', 'error'); return; }
      if (typeof window.nativeDeleteClip === 'function') {
        await window.nativeDeleteClip({ path: clip.filename });
        refreshClipsList();
        closeCustomModal();
      } else {
        showToast && showToast('Delete requires running inside the app.','error');
      }
    });
  }, 'danger'));

  menu.appendChild(makeItem('Reveal in folder', async () => {
    if (typeof window.nativeOpenClipsFolder === 'function') {
      await window.nativeOpenClipsFolder();
    } else showToast && showToast('Open folder requires running inside the app.','error');
  }));

  document.body.appendChild(menu);

  // reposition if the menu would go off-screen (open upward when near bottom)
  const rect = menu.getBoundingClientRect();
  const viewportH = window.innerHeight || document.documentElement.clientHeight;
  const viewportW = window.innerWidth || document.documentElement.clientWidth;
  let left = x + 6;
  let top = y + 6;
  if (rect.width && (left + rect.width > viewportW - 8)) {
    left = Math.max(8, viewportW - rect.width - 8);
  }
  if (rect.height && (top + rect.height > viewportH - 8)) {
    // open above
    top = Math.max(8, y - rect.height - 6);
  }
  menu.style.left = left + 'px';
  menu.style.top = top + 'px';

  const removeMenu = () => { menu.remove(); document.removeEventListener('click', removeMenu); };
  setTimeout(() => document.addEventListener('click', removeMenu), 20);
}


// refresh when the Clips tab is activated
(function(){
  const origSwitch = window.switchTab;
  if (typeof origSwitch === 'function') {
    window.switchTab = function(tab){
      origSwitch(tab);
      if (tab === 'clips') setTimeout(refreshClipsList, 120);
    }
  }
})();

// if app loads directly into clips tab, refresh at startup
if (document.readyState === 'complete' || document.readyState === 'interactive') {
  setTimeout(() => { if (document.getElementById('tab-clips') && !document.getElementById('tab-clips').classList.contains('hidden')) refreshClipsList(); }, 200);
} else {
  window.addEventListener('DOMContentLoaded', () => { if (document.getElementById('tab-clips') && !document.getElementById('tab-clips').classList.contains('hidden')) refreshClipsList(); });
}

// Helper: prompt user to choose target folder and import given paths
async function chooseImportTargetAndImport(paths){
  try {
    // get folders from nativeListClips
    let raw = null;
    try { raw = await window.nativeListClips(); } catch(e) { raw = null; }
    let folders = [];
    if (raw) {
      try { folders = (typeof raw === 'string') ? JSON.parse(raw) : raw; } catch(e){ folders = []; }
    }
    const folderNames = Array.isArray(folders) ? folders.map(f=>f.folder) : [];
    // build modal: use openCustomModal to set callback, then replace inputs with a select that has class modal-input
    openCustomModal('Import — choose destination folder', [{ placeholder: 'Destination folder' }], async (vals) => {
      // vals will be [selectValue, newInputValue] when modal-input elements are present
      const selVal = (vals && vals[0]) ? String(vals[0]).trim() : '';
      const newVal = (vals && typeof vals[1] !== 'undefined') ? String(vals[1]).trim() : '';
      let chosen = selVal;
      if (selVal === '__NEW_FOLDER__') {
        if (!newVal) { showToast && showToast('Please enter a new folder name', 'error'); return; }
        chosen = newVal;
      }
      if (!chosen) { showToast && showToast('Import cancelled: no folder chosen','error'); return; }
      if (typeof window.nativeStartClipImport === 'function' && typeof window.nativeClipImportStatus === 'function') {
        await importClipPaths(paths, chosen);
      } else {
        for (const p of paths) await window.nativeImportClip({ path: p, destFolder: chosen });
        await refreshClipsList();
      }
    });

    // Replace modal inputs with a select element
    const container = document.getElementById('modalInputs');
    if (!container) return;
    container.innerHTML = '';
    const sel = document.createElement('select');
    sel.className = 'modal-input';
    sel.style.width = '100%';
    sel.style.padding = '8px 10px';
    sel.style.borderRadius = '6px';
    sel.style.background = 'rgba(0,0,0,0.36)';
    sel.style.color = '#fff';
    // option to create new folder
    const optNew = document.createElement('option'); optNew.value = '__NEW_FOLDER__'; optNew.textContent = 'Create new folder...'; sel.appendChild(optNew);
    for (const n of folderNames) {
      const o = document.createElement('option'); o.value = n; o.textContent = n; sel.appendChild(o);
    }
    // If no folders exist, default to Imported
    if (folderNames.length === 0) {
      const o = document.createElement('option'); o.value = 'Imported'; o.textContent = 'Imported'; sel.appendChild(o);
    }

    container.appendChild(sel);
    // If user picks create new, show an input below
    const newInput = document.createElement('input');
    newInput.className = 'modal-input';
    newInput.placeholder = 'New folder name (if creating)';
    newInput.style.display = 'none';
    container.appendChild(newInput);

    sel.addEventListener('change', () => {
      if (sel.value === '__NEW_FOLDER__') newInput.style.display = '';
      else newInput.style.display = 'none';
    });

    // When Confirm is clicked openCustomModal will pass [select.value] or [input.value] depending — ensure callback handles fallback
  } catch (e) {
    console.error('chooseImportTargetAndImport error', e);
    showToast && showToast('Import failed', 'error');
  }
}

// Setup drag & drop and basic UI behaviors for the Clips list
(function setupClipsDrop(){

  const el = document.getElementById('clipsList');
  if (!el) return;
  el.addEventListener('dragover', (e) => { e.preventDefault(); el.classList.add('dragover'); });
  el.addEventListener('dragleave', (e) => { el.classList.remove('dragover'); });
  el.addEventListener('drop', async (e) => {
    e.preventDefault(); el.classList.remove('dragover');
    const files = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files.length ? e.dataTransfer.files : null;
    if (!files || files.length === 0) { showToast && showToast('No files detected in drop', 'error'); return; }
    // Collect native paths where available
    const paths = [];
    for (let i = 0; i < files.length; i++) {
      const f = files[i];
      const p = f.path || f.name;
      if (p) paths.push(p);
    }
    if (paths.length === 0) { showToast && showToast('No usable file paths in drop', 'error'); return; }

    // Ask user to pick destination folder, then import
    if (typeof window.nativeImportClip === 'function') {
      await chooseImportTargetAndImport(paths);
    } else {
      showToast && showToast('Import requires running inside the app to accept OS file drops', 'info');
    }
    setTimeout(refreshClipsList, 700);
  });
})();

// Simplified Medal-style library. Keep the native operations above, but expose
// clips as one searchable gallery instead of nested folder panels.
let simpleClipFolders = [];

function simpleClipBytes(value) {
  const bytes = Math.max(0, Number(value || 0));
  if (bytes < 1024 * 1024) return `${Math.max(1, Math.round(bytes / 1024))} KB`;
  if (bytes < 1024 * 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(bytes < 10 * 1024 * 1024 ? 1 : 0)} MB`;
  return `${(bytes / (1024 * 1024 * 1024)).toFixed(1)} GB`;
}

function simpleClipDate(value) {
  const time = Number(value || 0);
  if (!time) return 'Local clip';
  const elapsed = Math.max(0, Date.now() - time), minute = 60000, hour = 60 * minute, day = 24 * hour;
  if (elapsed < hour) return `${Math.max(1, Math.floor(elapsed / minute))}m ago`;
  if (elapsed < day) return `${Math.floor(elapsed / hour)}h ago`;
  if (elapsed < 7 * day) return `${Math.floor(elapsed / day)}d ago`;
  return new Date(time).toLocaleDateString(undefined, {day:'numeric', month:'short', year:new Date(time).getFullYear() === new Date().getFullYear() ? undefined : 'numeric'});
}

function simpleClipUrl(path) {
  let value = String(path || '');
  if (value && !value.startsWith('file://') && /^[a-zA-Z]:\\/.test(value)) value = `file:///${value.replace(/\\/g, '/')}`;
  return value;
}

function ensureSimpleClipUi() {
  const toolbar = document.querySelector('#tab-clips .clips-toolbar');
  if (toolbar && !toolbar.dataset.simple) {
    toolbar.dataset.simple = '1';
    toolbar.innerHTML = `
      <div><div>Clip Library</div><div class="clips-library-count" id="clipsLibraryCount">Loading clips…</div></div>
      <div class="clips-library-tools">
        <label class="clips-search"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><circle cx="11" cy="11" r="7"/><path d="m20 20-4-4"/></svg><input id="clipsSearchInput" type="search" placeholder="Search clips"></label>
        <select class="server-tool-input" id="clipsFolderFilter"><option value="">All folders</option></select>
        <select class="server-tool-input" id="clipsSort"><option value="newest">Newest</option><option value="oldest">Oldest</option><option value="name">Name</option><option value="size">Largest</option></select>
        <button class="action-btn clips-import-primary" onclick="pickAndImportClips('files')"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M12 3v12m0 0-4-4m4 4 4-4M4 21h16"/></svg>Import</button>
        <button class="action-btn clips-icon-action" title="Import folder" onclick="pickAndImportClips('folder')"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M3 7h6l2 2h10v10H3z"/></svg></button>
        <button class="action-btn clips-icon-action" title="New folder" onclick="createNewClipFolder()"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M12 5v14M5 12h14"/></svg></button>
        <button class="action-btn clips-icon-action" title="Open clips folder" onclick="openClipsFolder()"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M3 7h6l2 2h10v10H3z"/><path d="m9 15 3 3 3-3M12 18v-6"/></svg></button>
        <input type="file" id="clipsImportFiles" accept="video/*" multiple hidden onchange="handleClipsImport(event)">
        <input type="file" id="clipsImportInputDir" webkitdirectory directory multiple hidden onchange="handleClipsImport(event)">
      </div>`;
    document.getElementById('clipsSearchInput')?.addEventListener('input', renderSimpleClipLibrary);
    document.getElementById('clipsFolderFilter')?.addEventListener('change', renderSimpleClipLibrary);
    document.getElementById('clipsSort')?.addEventListener('change', renderSimpleClipLibrary);
  }
  const replay = document.getElementById('replayBufferPanel');
  if (replay && !replay.dataset.simple) {
    replay.dataset.simple = '1';
    const summary = replay.children[1];
    summary?.classList.add('replay-summary');
    const firstSetting = replay.querySelector('.replay-setting');
    const settings = document.createElement('button');
    settings.className = 'action-btn replay-settings-trigger';
    settings.textContent = 'Recording settings';
    settings.onclick = () => replay.classList.toggle('settings-open');
    replay.insertBefore(settings, firstSetting);
    const toggle = document.getElementById('clipRecorderButton');
    if (toggle) replay.insertBefore(toggle, firstSetting);
  }
  document.getElementById('clipsList')?.classList.add('clips-simple-grid');
}

function simpleClipCard(clip) {
  const card = document.createElement('article');
  card.className = 'simple-clip-card';
  card.dataset.clipPath = clip.filename;
  const preview = document.createElement('div');
  preview.className = 'simple-clip-preview';
  if (clip.thumbnail) {
    const image = document.createElement('img'); image.src = clip.thumbnail; image.alt = ''; preview.appendChild(image);
  } else {
    const video = document.createElement('video'); video.src = simpleClipUrl(clip.filename); video.preload = 'metadata'; video.muted = true;
    video.addEventListener('loadedmetadata', () => { try { video.currentTime = Math.min(.35, Math.max(0, Number(video.duration || 0) / 5)); } catch (_) {} }, {once:true});
    preview.appendChild(video);
  }
  const play = document.createElement('div'); play.className = 'simple-clip-play'; play.innerHTML = '<i>▶</i>'; preview.appendChild(play);
  const body = document.createElement('div'); body.className = 'simple-clip-body';
  const title = document.createElement('div'); title.className = 'simple-clip-title';
  title.innerHTML = `<strong title="${escapeHtml(clip.name)}">${escapeHtml(String(clip.name || '').replace(/\.[^.]+$/, ''))}</strong><span>${escapeHtml(clip.folder)} · ${simpleClipBytes(clip.size)} · ${simpleClipDate(clip.modifiedAt)}</span>`;
  const actions = document.createElement('div'); actions.className = 'simple-clip-actions';
  const share = document.createElement('button'); share.title = getSharedClipLink(clip.filename) ? 'Copy link' : 'Create link'; share.innerHTML = getSharedClipLink(clip.filename) ? '↗' : '↑'; share.onclick = event => { event.stopPropagation(); handleClipShareAction(clip); };
  const more = document.createElement('button'); more.title = 'More'; more.textContent = '⋯'; more.onclick = event => { event.stopPropagation(); showFloatingContextMenu(clip, clip.folder, event.pageX, event.pageY); };
  actions.append(share, more); body.append(title, actions); card.append(preview, body);
  card.onclick = () => playClip(clip.filename);
  card.draggable = true;
  card.addEventListener('dragstart', event => { event.dataTransfer?.setData('text/plain', clip.filename); card.style.opacity = '.55'; });
  card.addEventListener('dragend', () => { card.style.opacity = ''; });
  return card;
}

function renderSimpleClipLibrary() {
  ensureSimpleClipUi();
  const container = document.getElementById('clipsList'); if (!container) return;
  const query = String(document.getElementById('clipsSearchInput')?.value || '').trim().toLowerCase();
  const folder = document.getElementById('clipsFolderFilter')?.value || '';
  const sort = document.getElementById('clipsSort')?.value || 'newest';
  let clips = simpleClipFolders.flatMap(group => (group.clips || []).map(clip => ({...clip, folder:group.folder})));
  const total = clips.length;
  clips = clips.filter(clip => (!folder || clip.folder === folder) && (!query || `${clip.name} ${clip.folder}`.toLowerCase().includes(query)));
  clips.sort((a,b) => sort === 'oldest' ? Number(a.modifiedAt||0)-Number(b.modifiedAt||0) : sort === 'name' ? String(a.name).localeCompare(String(b.name)) : sort === 'size' ? Number(b.size||0)-Number(a.size||0) : Number(b.modifiedAt||0)-Number(a.modifiedAt||0));
  const count = document.getElementById('clipsLibraryCount'); if (count) count.textContent = `${total} clip${total===1?'':'s'} on this device`;
  container.replaceChildren();
  if (!clips.length) {
    const empty = document.createElement('div'); empty.className = 'clips-empty-state'; empty.innerHTML = `<div><strong>${total?'No matching clips':'No clips yet'}</strong><span>${total?'Try another search or folder.':'Import a video or save your first replay.'}</span></div>`; container.appendChild(empty); return;
  }
  clips.forEach(clip => container.appendChild(simpleClipCard(clip)));
}

refreshClipsList = async function refreshSimpleClipsList() {
  ensureSimpleClipUi();
  const container = document.getElementById('clipsList');
  if (typeof window.nativeListClips !== 'function') { if(container)container.innerHTML='<div class="clips-empty-state"><div><strong>Open Y4hrware</strong><span>The Clip Manager needs the desktop app.</span></div></div>'; return; }
  try {
    const raw = await window.nativeListClips();
    simpleClipFolders = Array.isArray(raw) ? raw : JSON.parse(raw || '[]');
    const select = document.getElementById('clipsFolderFilter'), selected = select?.value || '';
    if (select) { select.innerHTML = '<option value="">All folders</option>' + simpleClipFolders.map(group => `<option value="${escapeHtml(group.folder)}">${escapeHtml(group.folder)}</option>`).join(''); select.value = simpleClipFolders.some(group => group.folder === selected) ? selected : ''; }
    renderSimpleClipLibrary();
  } catch (error) {
    console.error('Unable to load clips', error);
    if(container)container.innerHTML='<div class="clips-empty-state"><div><strong>Clips unavailable</strong><span>Try refreshing the library.</span></div></div>';
  }
};

let clipLibraryFolder = '';
let clipSelectionMode = false;
const selectedClipPaths = new Set();

function ensureClipLibraryV2() {
  const toolbar = document.querySelector('#tab-clips .clips-toolbar');
  if (toolbar && !toolbar.dataset.libraryV2) {
    toolbar.dataset.libraryV2 = '1';
    toolbar.innerHTML = `
      <div class="clips-heading"><div>My clips</div><div class="clips-library-count" id="clipsLibraryCount">Loading...</div></div>
      <div class="clips-library-tools">
        <label class="clips-search"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><circle cx="11" cy="11" r="7"/><path d="m20 20-4-4"/></svg><input id="clipsSearchInput" type="search" placeholder="Search your clips"></label>
        <button class="action-btn clips-import-primary" onclick="pickAndImportClips('files')"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M12 3v12m0 0-4-4m4 4 4-4M4 21h16"/></svg>Import</button>
        <button class="action-btn clips-icon-action" title="More library actions" id="clipsLibraryMenuButton"><svg viewBox="0 0 24 24" fill="currentColor"><circle cx="5" cy="12" r="1.8"/><circle cx="12" cy="12" r="1.8"/><circle cx="19" cy="12" r="1.8"/></svg></button>
        <div class="clips-library-menu hidden" id="clipsLibraryMenu"><button id="clipsImportFolderAction">Import folder</button><button id="clipsNewFolderAction">New folder</button><button id="clipsOpenFolderAction">Open in Explorer</button></div>
        <input type="file" id="clipsImportFiles" accept="video/*" multiple hidden onchange="handleClipsImport(event)">
        <input type="file" id="clipsImportInputDir" webkitdirectory directory multiple hidden onchange="handleClipsImport(event)">
      </div>`;
    document.getElementById('clipsSearchInput').addEventListener('input', renderClipLibraryV2);
    document.getElementById('clipsLibraryMenuButton').onclick = event => { event.stopPropagation(); document.getElementById('clipsLibraryMenu').classList.toggle('hidden'); };
    document.getElementById('clipsImportFolderAction').onclick = () => pickAndImportClips('folder');
    document.getElementById('clipsNewFolderAction').onclick = createNewClipFolder;
    document.getElementById('clipsOpenFolderAction').onclick = openClipsFolder;
    const importButton=toolbar.querySelector('.clips-import-primary');
    const recorderButton=document.createElement('button');recorderButton.className='action-btn clips-recorder-open';recorderButton.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><circle cx="12" cy="12" r="7"/><circle cx="12" cy="12" r="2"/></svg>Recording';recorderButton.onclick=()=>document.getElementById('replayBufferPanel')?.classList.toggle('replay-visible');
    const selectButton=document.createElement('button');selectButton.className='action-btn clips-select-mode';selectButton.textContent='Select';selectButton.onclick=()=>{clipSelectionMode=!clipSelectionMode;if(!clipSelectionMode)selectedClipPaths.clear();renderClipLibraryV2()};
    importButton.parentNode.insertBefore(recorderButton,importButton);importButton.parentNode.insertBefore(selectButton,importButton);
  }
  const list = document.getElementById('clipsList');
  if (list && !document.getElementById('clipsBrowser')) {
    const browser = document.createElement('div'); browser.className = 'clips-browser'; browser.id = 'clipsBrowser';
    const rail = document.createElement('aside'); rail.className = 'clips-folder-rail'; rail.id = 'clipsFolderRail';
    list.parentNode.insertBefore(browser, list); browser.append(rail, list);
  }
  list?.classList.add('clips-simple-grid');
}

function clipActionSvg(type) {
  return type === 'share'
    ? '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M12 16V4m0 0-4 4m4-4 4 4"/><path d="M5 13v6h14v-6"/></svg>'
    : '<svg viewBox="0 0 24 24" fill="currentColor"><circle cx="5" cy="12" r="1.7"/><circle cx="12" cy="12" r="1.7"/><circle cx="19" cy="12" r="1.7"/></svg>';
}

function startInlineClipRename(clip, title, card) {
  if (title.querySelector('input')) return;
  const currentName=String(clip.name||'').replace(/\.[^.]+$/,'');
  const input=document.createElement('input');input.className='clip-inline-title';input.value=currentName;input.maxLength=120;
  const strong=title.querySelector('strong');strong.replaceWith(input);card.draggable=false;input.focus();input.select();
  let finished=false;
  const finish=async save=>{
    if(finished)return;finished=true;
    const nextName=input.value.trim();
    if(!save||!nextName||nextName===currentName){input.replaceWith(strong);card.draggable=true;return}
    input.disabled=true;
    try{
      const oldPath=clip.filename;
      const result=parseNativeReply(await window.nativeRenameClip({path:oldPath,name:nextName}));
      if(result?.success===false){showToast?.(result.error||'Could not rename clip','error');input.replaceWith(strong);card.draggable=true;return}
      const newPath=result?.path||oldPath;
      const newName=result?.name||`${nextName}${String(clip.name||'').match(/\.[^.]+$/)?.[0]||''}`;
      for(const group of simpleClipFolders){const stored=(group.clips||[]).find(item=>item.filename===oldPath);if(stored){stored.filename=newPath;stored.name=newName;stored.thumbnail='';break}}
      renderClipLibraryV2();
    }catch(error){showToast?.('Could not rename clip','error');input.replaceWith(strong);card.draggable=true}
  };
  input.onclick=event=>event.stopPropagation();
  input.onkeydown=event=>{event.stopPropagation();if(event.key==='Enter'){event.preventDefault();finish(true)}else if(event.key==='Escape'){event.preventDefault();finish(false)}};
  input.onblur=()=>finish(true);
}

function clipCardV2(clip) {
  const card = document.createElement('article'); card.className = 'simple-clip-card';
  const preview = document.createElement('div'); preview.className = 'simple-clip-preview';
  if (clip.thumbnail) { const image=document.createElement('img'); image.src=clip.thumbnail; image.alt=''; preview.appendChild(image); }
  else { const video=document.createElement('video'); video.src=simpleClipUrl(clip.filename); video.preload='metadata'; video.muted=true; video.loop=true; video.addEventListener('loadedmetadata',()=>{try{video.currentTime=Math.min(.35,Math.max(0,Number(video.duration||0)/5))}catch(_){}},{once:true}); card.addEventListener('mouseenter',()=>video.play().catch(()=>{}));card.addEventListener('mouseleave',()=>{video.pause();try{video.currentTime=Math.min(.35,Math.max(0,Number(video.duration||0)/5))}catch(_){}}); preview.appendChild(video); }
  const play=document.createElement('div'); play.className='simple-clip-play'; play.innerHTML='<i><svg viewBox="0 0 24 24" fill="currentColor"><path d="m9 7 9 5-9 5z"/></svg></i>'; preview.appendChild(play);
  const body=document.createElement('div'); body.className='simple-clip-body';
  const title=document.createElement('div'); title.className='simple-clip-title'; title.innerHTML=`<strong title="Click to rename">${escapeHtml(String(clip.name||'').replace(/\.[^.]+$/,''))}</strong><span>${escapeHtml(clip.folder)} &nbsp; ${simpleClipBytes(clip.size)} &nbsp; ${simpleClipDate(clip.modifiedAt)}</span>`;
  title.querySelector('strong').onclick=event=>{event.stopPropagation();startInlineClipRename(clip,title,card)};
  const actions=document.createElement('div'); actions.className='simple-clip-actions';
  const share=document.createElement('button'); share.title=getSharedClipLink(clip.filename)?'Copy link':'Create link'; share.innerHTML=clipActionSvg('share'); share.onclick=event=>{event.stopPropagation();handleClipShareAction(clip)};
  const more=document.createElement('button'); more.title='More actions'; more.innerHTML=clipActionSvg('more'); more.onclick=event=>{event.stopPropagation();showFloatingContextMenu(clip,clip.folder,event.pageX,event.pageY)};
  const select=document.createElement('button');select.className='clip-select-check';select.setAttribute('aria-label','Select clip');select.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.5"><path d="m6 12 4 4 8-9"/></svg>';select.onclick=event=>{event.stopPropagation();selectedClipPaths.has(clip.filename)?selectedClipPaths.delete(clip.filename):selectedClipPaths.add(clip.filename);renderClipLibraryV2()};preview.appendChild(select);
  if(clipSelectionMode)card.classList.add('selection-mode');if(selectedClipPaths.has(clip.filename))card.classList.add('selected');
  actions.append(share,more); body.append(title,actions); card.append(preview,body); card.onclick=()=>clipSelectionMode?select.click():openClipDetail(clip);
  card.draggable=true; card.addEventListener('dragstart',event=>{event.dataTransfer?.setData('text/plain',clip.filename);card.style.opacity='.55'}); card.addEventListener('dragend',()=>{card.style.opacity=''});
  return card;
}

function renderClipLibraryV2() {
  ensureClipLibraryV2();
  const list=document.getElementById('clipsList'),rail=document.getElementById('clipsFolderRail'); if(!list||!rail)return;
  const selectModeButton=document.querySelector('.clips-select-mode');if(selectModeButton){selectModeButton.textContent=clipSelectionMode?'Done':'Select';selectModeButton.classList.toggle('active',clipSelectionMode)}
  const query=String(document.getElementById('clipsSearchInput')?.value||'').trim().toLowerCase();
  let clips=simpleClipFolders.flatMap(group=>(group.clips||[]).map(clip=>({...clip,folder:group.folder}))),total=clips.length;
  clips=clips.filter(clip=>(!clipLibraryFolder||clip.folder===clipLibraryFolder)&&(!query||`${clip.name} ${clip.folder}`.toLowerCase().includes(query))).sort((a,b)=>Number(b.modifiedAt||0)-Number(a.modifiedAt||0));
  const count=document.getElementById('clipsLibraryCount'); if(count)count.textContent=`${total} clip${total===1?'':'s'}`;
  const railButton=(folder,label,amount)=>{const button=document.createElement('button');if(clipLibraryFolder===folder)button.classList.add('active');button.innerHTML=`<span><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">${folder?'<path d="M3 7h6l2 2h10v10H3z"/>':'<rect x="4" y="5" width="16" height="14" rx="2"/><path d="m10 9 5 3-5 3z"/>'}</svg>${escapeHtml(label)}</span><small>${amount}</small>`;button.onclick=()=>{clipLibraryFolder=folder;renderClipLibraryV2()};return button};
  rail.replaceChildren();const libraryTitle=document.createElement('div');libraryTitle.className='clips-rail-title';libraryTitle.textContent='Clips';rail.append(libraryTitle,railButton('','All clips',total));
  const folderTitle=document.createElement('div');folderTitle.className='clips-rail-title folders';folderTitle.textContent='Folders';rail.appendChild(folderTitle);simpleClipFolders.forEach(group=>rail.appendChild(railButton(group.folder,group.folder,(group.clips||[]).length)));
  list.replaceChildren();if(!clips.length){const empty=document.createElement('div');empty.className='clips-empty-state';empty.innerHTML=`<div><strong>${total?'No matching clips':'No clips yet'}</strong><span>${total?'Try another folder or search.':'Import a video or save your first replay.'}</span></div>`;list.appendChild(empty)}else clips.forEach(clip=>list.appendChild(clipCardV2(clip)));
  browserSelectionBar();
}

function browserSelectionBar(){const browser=document.getElementById('clipsBrowser');if(!browser)return;browser.querySelector('.clips-selection-bar')?.remove();if(!clipSelectionMode)return;const bar=document.createElement('div');bar.className='clips-selection-bar';bar.innerHTML=`<strong>${selectedClipPaths.size} selected</strong><select class="server-tool-input"><option value="">Move to...</option>${simpleClipFolders.map(group=>`<option value="${escapeHtml(group.folder)}">${escapeHtml(group.folder)}</option>`).join('')}</select><button class="action-btn" data-action="move" ${selectedClipPaths.size?'':'disabled'}>Move</button><button class="action-btn danger" data-action="delete" ${selectedClipPaths.size?'':'disabled'}>Trash</button><button class="action-btn" data-action="cancel">Cancel</button>`;bar.querySelector('[data-action="move"]').onclick=()=>bulkMoveClips(bar.querySelector('select').value);bar.querySelector('[data-action="delete"]').onclick=bulkDeleteClips;bar.querySelector('[data-action="cancel"]').onclick=()=>{clipSelectionMode=false;selectedClipPaths.clear();renderClipLibraryV2()};browser.appendChild(bar)}

refreshClipsList = async function refreshClipLibraryV2() {
  ensureSimpleClipUi(); ensureClipLibraryV2(); const list=document.getElementById('clipsList');
  if(typeof window.nativeListClips!=='function'){list.innerHTML='<div class="clips-empty-state"><div><strong>Open Y4hrware</strong><span>The Clip Manager needs the desktop app.</span></div></div>';return}
  try{const raw=await window.nativeListClips();simpleClipFolders=Array.isArray(raw)?raw:JSON.parse(raw||'[]');if(clipLibraryFolder&&!simpleClipFolders.some(group=>group.folder===clipLibraryFolder))clipLibraryFolder='';renderClipLibraryV2()}catch(error){console.error('Unable to load clips',error);list.innerHTML='<div class="clips-empty-state"><div><strong>Clips unavailable</strong><span>Try refreshing the library.</span></div></div>'}
};

function closeClipDetail() {
  const browser=document.getElementById('clipsBrowser');browser?.classList.remove('detail-open');browser?.querySelector('.clip-detail')?.remove();
}

function openClipDetail(clip) {
  const browser=document.getElementById('clipsBrowser');if(!browser)return;
  closeClipDetail();browser.classList.add('detail-open');
  const detail=document.createElement('section');detail.className='clip-detail';
  const player=document.createElement('div');player.className='clip-detail-player';
  const back=document.createElement('button');back.className='clip-detail-back';back.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="m15 18-6-6 6-6"/></svg>Back to clips';back.onclick=closeClipDetail;
  const video=document.createElement('video');video.src=simpleClipUrl(clip.filename);video.controls=true;video.autoplay=true;video.playsInline=true;
  player.append(back,video);
  const panel=document.createElement('aside');panel.className='clip-detail-panel';
  panel.innerHTML=`<div class="clip-detail-label">Details</div><label class="clip-title-editor"><span>Name</span><input id="clipDetailTitle" value="${escapeHtml(String(clip.name||'').replace(/\.[^.]+$/,''))}" maxlength="120"></label><div class="clip-detail-meta"><span>Folder<b>${escapeHtml(clip.folder)}</b></span><span>Size<b>${simpleClipBytes(clip.size)}</b></span><span>Date<b>${simpleClipDate(clip.modifiedAt)}</b></span></div><button class="action-btn clip-detail-primary" id="clipDetailRename">Save</button><button class="action-btn" id="clipDetailShare">${getSharedClipLink(clip.filename)?'Copy link':'Share clip'}</button><label class="clip-detail-move"><span>Move to</span><select class="server-tool-input" id="clipDetailFolder">${simpleClipFolders.filter(group=>group.folder!==clip.folder).map(group=>`<option value="${escapeHtml(group.folder)}">${escapeHtml(group.folder)}</option>`).join('')}</select></label><button class="action-btn" id="clipDetailMove">Move</button><button class="action-btn clip-detail-delete" id="clipDetailDelete">Move to trash</button>`;
  panel.querySelector('#clipDetailRename').onclick=async()=>{const name=panel.querySelector('#clipDetailTitle').value.trim();if(!name)return;const result=parseNativeReply(await window.nativeRenameClip({path:clip.filename,name}));if(result?.success===false)return showToast?.(result.error||'Rename failed','error');showToast?.('Clip renamed','ok');closeClipDetail();await refreshClipsList()};
  panel.querySelector('#clipDetailShare').onclick=()=>handleClipShareAction(clip);
  const moveButton=panel.querySelector('#clipDetailMove'),folderSelect=panel.querySelector('#clipDetailFolder');if(!folderSelect.options.length){moveButton.disabled=true;folderSelect.disabled=true}
  moveButton.onclick=async()=>{const result=parseNativeReply(await window.nativeMoveClip({path:clip.filename,destFolder:folderSelect.value}));if(result?.success===false)return showToast?.(result.error||'Move failed','error');showToast?.('Clip moved','ok');closeClipDetail();await refreshClipsList()};
  panel.querySelector('#clipDetailDelete').onclick=async()=>{if(!confirm(`Move "${clip.name}" to trash?`))return;const result=parseNativeReply(await window.nativeDeleteClip({path:clip.filename}));if(result?.success===false)return showToast?.(result.error||'Delete failed','error');showToast?.('Clip moved to trash','ok');closeClipDetail();await refreshClipsList()};
  detail.append(player,panel);browser.appendChild(detail);
}

async function bulkMoveClips(folder) {
  if(!folder||!selectedClipPaths.size)return;
  for(const path of [...selectedClipPaths])await window.nativeMoveClip({path,destFolder:folder});
  selectedClipPaths.clear();clipSelectionMode=false;showToast?.('Clips moved','ok');await refreshClipsList();
}

async function bulkDeleteClips() {
  if(!selectedClipPaths.size||!confirm(`Move ${selectedClipPaths.size} selected clip(s) to trash?`))return;
  for(const path of [...selectedClipPaths])await window.nativeDeleteClip({path});
  selectedClipPaths.clear();clipSelectionMode=false;showToast?.('Clips moved to trash','ok');await refreshClipsList();
}

loadReplayRecorderSettings();

// Debug: attempt one-time refresh so we log nativeListClips reply even if the tab isn't activated yet
setTimeout(() => {
  try {
    console.debug('ui_clips.js: performing initial debug refreshClipsList()');
    refreshClipsList();
  } catch (e) {
    console.debug('ui_clips.js: initial refresh failed', e);
  }
}, 500);
