let groups=[],activeFolder='__home__',activeClip=null,activeDetailsClip=null,pendingFolderParent='',selectedFolder='',recordPoll=null,themePoll=null,libraryState='loading',replaySaving=false,lastRecorderErrorShown='',lastAutoClipErrorShown='',lastAutoClipEventCount=0,recorderWanted=false,recoveryTimer=null,recoveryAttempts=0,recoveryInProgress=false,recorderWasRecording=false,clipPlayerCleanup=null;
const DEMO_ACCENT=null; // null = keep the accent color from your theme; set e.g. '#7c5cf0' to force the demo violet
const DEMO_LOOK=true; // set to false to give control of colors / wallpaper back to your theme settings
if(DEMO_LOOK)document.documentElement.classList.add('demo-look');
let viewMode='grid',lastTreeActive=null,expandedFolders=new Set(),detailList=[];
try{viewMode=localStorage.getItem('y4h-view-mode')==='list'?'list':'grid';expandedFolders=new Set(JSON.parse(localStorage.getItem('y4h-expanded-folders')||'[]'))}catch{}
const TEMPORARY_OFFLINE_MODE=window.__Y4HRWARE_TEMPORARY_OFFLINE_MODE__===true;
if(TEMPORARY_OFFLINE_MODE){const badge=document.createElement('span');badge.textContent='OFFLINE TEST · LOCAL MEMBER SESSION';badge.style.cssText='position:fixed;z-index:1200;top:8px;left:50%;transform:translateX(-50%);padding:4px 8px;border:1px solid rgba(232,160,76,.5);border-radius:999px;background:#241a10;color:#ffd39c;font-size:9px;font-weight:800;letter-spacing:.08em;pointer-events:none';document.querySelector('.titlebar')?.append(badge)}
const LOCAL_NO_LICENSE_MODE=window.__Y4HRWARE_NO_LICENSE_MODE__===true;
if(LOCAL_NO_LICENSE_MODE){const badge=document.createElement('span');badge.textContent='NO LICENSE · LOCAL TEST';badge.style.cssText='position:fixed;z-index:1200;top:8px;left:50%;transform:translateX(-50%);padding:4px 8px;border:1px solid rgba(79,191,122,.5);border-radius:999px;background:#10231a;color:#a8f0c2;font-size:9px;font-weight:800;letter-spacing:.08em;pointer-events:none';document.querySelector('.titlebar')?.append(badge)}
let lastReplaySaveError='';
let clipSettings={hoverPreview:true,compactGrid:false,sortOrder:'newest',autoRecord:false,autoClipOnKill:false,includeCursor:true,audioCapture:'system',compatibilityMode:false,debugFrameDump:false,enhancement:'off',captureMode:'screen',targetGame:'auto'};
let clipShareLinks={};try{clipShareLinks=JSON.parse(localStorage.getItem('y4h-clip-share-links')||'{}')}catch{}
let favoriteClipPaths=new Set();try{favoriteClipPaths=new Set(JSON.parse(localStorage.getItem('y4h-favorite-clips')||'[]'))}catch{}
function sharedClipUrl(clip){return clipShareLinks[String(clip?.filename||'')]||''}
function rememberClipShareUrl(clip,value){clipShareLinks[String(clip.filename)]=value;localStorage.setItem('y4h-clip-share-links',JSON.stringify(clipShareLinks))}
function isFavorite(clip){return favoriteClipPaths.has(String(clip?.filename||''))}
function setFavorite(clip,value){const path=String(clip?.filename||'');if(!path)return;if(value)favoriteClipPaths.add(path);else favoriteClipPaths.delete(path);localStorage.setItem('y4h-favorite-clips',JSON.stringify([...favoriteClipPaths]));renderFolders()}
function replaceClipPath(oldPath,newPath){if(oldPath===newPath)return;if(favoriteClipPaths.delete(oldPath))favoriteClipPaths.add(newPath);if(Object.prototype.hasOwnProperty.call(clipShareLinks,oldPath)){clipShareLinks[newPath]=clipShareLinks[oldPath];delete clipShareLinks[oldPath];localStorage.setItem('y4h-clip-share-links',JSON.stringify(clipShareLinks))}localStorage.setItem('y4h-favorite-clips',JSON.stringify([...favoriteClipPaths]))}
function updateRenamedClip(oldPath,newPath,newName){
 for(const group of groups)for(const clip of group.clips||[])if(clip.filename===oldPath){clip.filename=newPath;clip.name=newName}
 replaceClipPath(oldPath,newPath)
}
function ensureRecorderErrorDetail(){
 const modal=document.querySelector('#recModal .modal');
 if(!modal)return;
 let detail=document.getElementById('recErrorDetail');
 if(!detail){detail=document.createElement('small');detail.id='recErrorDetail'}
 detail.className='rec-error-detail';
 detail.setAttribute('role','alert');
 detail.hidden=true;
 detail.style.cssText='display:none;max-width:none;margin:12px 0 0;color:#ff9b9b;font-size:12px;line-height:1.5;overflow-wrap:anywhere';
 modal.querySelector('.modal-head')?.after(detail);
}
async function releaseClipPlayback(clip){
 const source=url(clip.filename);
 const videos=[...document.querySelectorAll('video')].filter(video=>video.getAttribute('src')===source||video.src===source);
 await Promise.all(videos.map(video=>new Promise(resolve=>{
  let settled=false;
  const finish=()=>{if(settled)return;settled=true;clearTimeout(timer);video.removeEventListener('emptied',finish);resolve()};
  const timer=setTimeout(finish,250);
  video.addEventListener('emptied',finish,{once:true});
  video.pause();video.removeAttribute('src');video.load()
 })))
}
async function renameClipFile(clip,name){
 await releaseClipPlayback(clip);
 const oldPath=clip.filename,result=reply(await nativeRenameClip({path:oldPath,name}));
 if(result.success===false)throw new Error(result.error||'Rename failed');
 const newPath=result.path||oldPath,newName=result.name||name+videoExt(clip.name);
 updateRenamedClip(oldPath,newPath,newName);
 clip.filename=newPath;clip.name=newName
}
const videoExt=name=>String(name||'').match(/\.[^.]+$/)?.[0]||'';
const cleanName=name=>String(name||'').replace(/\.[^.]+$/,'');
const reply=value=>{if(typeof value!=='string')return value||{};try{return JSON.parse(value)}catch{return {success:false,error:value}}};
const esc=value=>String(value??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const url=path=>{const value=String(path||'');return value&&!value.startsWith('file://')&&/^[a-zA-Z]:\\/.test(value)?`file:///${value.replace(/\\/g,'/')}`:value};
const bytes=n=>{const value=Number(n)||0;if(value<1024)return `${value} B`;if(value<1048576)return `${Math.max(1,Math.round(value/1024))} KB`;if(value<1073741824)return `${(value/1048576).toFixed(value<10485760?1:0)} MB`;return `${(value/1073741824).toFixed(1)} GB`};
const clipDate=value=>{const date=new Date(Number(value)||0);return Number.isNaN(date.getTime())||!Number(value)?'Date unavailable':new Intl.DateTimeFormat(undefined,{month:'short',day:'numeric',year:date.getFullYear()!==new Date().getFullYear()?'numeric':undefined}).format(date)};
let activeStyledSelect=null;
function syncStyledSelect(select){
 const wrapper=select?._styledWrapper;if(!wrapper)return;
 const trigger=wrapper.querySelector('.styled-select-control'),value=wrapper.querySelector('.styled-select-value'),menu=wrapper._styledMenu;
 const selected=select.selectedOptions[0];
 value.textContent=selected?.textContent||'Select an option';
 trigger.disabled=select.disabled||select.options.length===0;
 trigger.setAttribute('aria-label',select.getAttribute('aria-label')||select.closest('label')?.childNodes[0]?.textContent?.trim()||selected?.textContent||'Select option');
 if(menu){
  menu.replaceChildren();
  for(const option of select.options){
   const item=document.createElement('button');
   item.type='button';item.className='styled-select-option';item.setAttribute('role','option');item.setAttribute('aria-selected',String(option.selected));item.disabled=option.disabled;item.hidden=option.hidden;item.textContent=option.textContent;
   item.addEventListener('click',()=>{if(item.disabled)return;select.value=option.value;select.dispatchEvent(new Event('input',{bubbles:true}));select.dispatchEvent(new Event('change',{bubbles:true}));closeStyledSelect(true)});
   item.addEventListener('keydown',event=>{const options=[...menu.querySelectorAll('.styled-select-option:not(:disabled):not([hidden])')],index=options.indexOf(item);if(event.key==='ArrowDown'||event.key==='ArrowUp'){event.preventDefault();options[(index+(event.key==='ArrowDown'?1:options.length-1))%options.length]?.focus()}else if(event.key==='Home'){event.preventDefault();options[0]?.focus()}else if(event.key==='End'){event.preventDefault();options.at(-1)?.focus()}else if(event.key==='Escape'){event.preventDefault();closeStyledSelect(true)}});
   menu.append(item)
  }
 }
}
function positionStyledSelect(wrapper){
 const menu=wrapper?._styledMenu,trigger=wrapper?.querySelector('.styled-select-control');if(!menu||!trigger)return;
 const rect=trigger.getBoundingClientRect(),gap=6,padding=10,width=Math.max(rect.width,180),menuHeight=Math.min(menu.scrollHeight,280,window.innerHeight-padding*2),spaceBelow=window.innerHeight-rect.bottom-padding,placeAbove=spaceBelow<Math.min(menuHeight,150)&&rect.top>spaceBelow;
 const top=placeAbove?Math.max(padding,rect.top-gap-menuHeight):Math.min(window.innerHeight-padding-menuHeight,rect.bottom+gap),left=Math.max(padding,Math.min(rect.left,window.innerWidth-padding-width));
 menu.style.top=`${top}px`;menu.style.left=`${left}px`;menu.style.width=`${Math.min(width,window.innerWidth-padding*2)}px`;menu.style.maxHeight=`${Math.min(280,window.innerHeight-padding*2)}px`
}
function closeStyledSelect(restoreFocus=false){
 if(!activeStyledSelect)return;
 const wrapper=activeStyledSelect;wrapper.classList.remove('open');wrapper.querySelector('.styled-select-control')?.setAttribute('aria-expanded','false');wrapper._styledMenu?.remove();wrapper._styledMenu=null;activeStyledSelect=null;
 if(restoreFocus)wrapper.querySelector('.styled-select-control')?.focus()
}
function openStyledSelect(wrapper){
 if(activeStyledSelect===wrapper){closeStyledSelect();return}
 closeStyledSelect();
 const select=wrapper.querySelector('select'),trigger=wrapper.querySelector('.styled-select-control'),menu=document.createElement('div');
 wrapper.classList.add('open');trigger.setAttribute('aria-expanded','true');menu.className='styled-select-menu';menu.setAttribute('role','listbox');menu.setAttribute('aria-label',trigger.getAttribute('aria-label'));wrapper._styledMenu=menu;activeStyledSelect=wrapper;syncStyledSelect(select);document.body.append(menu);positionStyledSelect(wrapper);
 const options=[...menu.querySelectorAll('.styled-select-option:not(:disabled):not([hidden])')],selected=options.find(option=>option.getAttribute('aria-selected')==='true')||options[0];selected?.focus();if(selected)menu.scrollTop=Math.max(0,selected.offsetTop-menu.clientHeight/2)
}
function enhanceStyledSelect(select){
 if(select._styledWrapper||!select.isConnected)return;
 const wrapper=document.createElement('span');wrapper.className=`styled-select ${select.className||''}`.trim();select.parentNode.insertBefore(wrapper,select);wrapper.append(select);select.classList.add('styled-select-native');select._styledWrapper=wrapper;
 const trigger=document.createElement('button');trigger.type='button';trigger.className='styled-select-control';trigger.setAttribute('aria-haspopup','listbox');trigger.setAttribute('aria-expanded','false');trigger.innerHTML='<span class="styled-select-value"></span><svg class="styled-select-chevron" viewBox="0 0 20 20" fill="none" aria-hidden="true"><path d="m5 7.5 5 5 5-5" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>';wrapper.insertBefore(trigger,select);trigger.addEventListener('click',()=>openStyledSelect(wrapper));trigger.addEventListener('keydown',event=>{if(['ArrowDown','ArrowUp','Enter',' '].includes(event.key)){event.preventDefault();openStyledSelect(wrapper)}else if(event.key==='Escape')closeStyledSelect()});select.addEventListener('change',()=>syncStyledSelect(select));syncStyledSelect(select)
}
function syncAllStyledSelects(root=document){root.querySelectorAll('select').forEach(select=>{enhanceStyledSelect(select);syncStyledSelect(select)})}
function installStyledSelects(){
 syncAllStyledSelects();
 const observer=new MutationObserver(records=>{for(const record of records){if(record.type==='childList'){record.addedNodes.forEach(node=>{if(node.nodeType!==Node.ELEMENT_NODE)return;if(node.matches('select'))enhanceStyledSelect(node);node.querySelectorAll?.('select').forEach(enhanceStyledSelect);const parentSelect=node.parentElement?.closest('select');if(parentSelect)syncStyledSelect(parentSelect)});if(record.target instanceof HTMLSelectElement)syncStyledSelect(record.target)}}});
 observer.observe(document.body,{childList:true,subtree:true});
 document.addEventListener('pointerdown',event=>{if(activeStyledSelect&&!event.target.closest('.styled-select')&&!event.target.closest('.styled-select-menu'))closeStyledSelect()});
 document.addEventListener('keydown',event=>{if(event.key==='Escape'&&activeStyledSelect)closeStyledSelect(true)});
 window.addEventListener('resize',()=>activeStyledSelect&&positionStyledSelect(activeStyledSelect));
 window.addEventListener('scroll',()=>activeStyledSelect&&positionStyledSelect(activeStyledSelect),true)
}
function toast(message,duration=2200,isError=false){const el=document.getElementById('toast');el.textContent=message;el.dataset.error=String(isError);el.classList.add('show');clearTimeout(el._t);el._t=setTimeout(()=>el.classList.remove('show'),duration)}
function showClipUpdateProgress(percent,detail){const value=Math.max(0,Math.min(100,Number(percent)||0));document.getElementById('updateScreen')?.classList.add('open');const bar=document.getElementById('updateBar'),label=document.getElementById('updatePercent'),copy=document.getElementById('updateDetail');if(bar)bar.style.width=`${value}%`;if(label)label.textContent=`${value}%`;if(copy&&detail)copy.textContent=detail}
document.getElementById('drag').addEventListener('mousedown',()=>window.nativeStartDrag?.());
document.getElementById('search').addEventListener('input',render);
async function refresh(){
 libraryState='loading';
 render();
 try{
  if(typeof window.nativeRecoverInterruptedBuffer==='function'){
   try{
    const recovery=reply(await window.nativeRecoverInterruptedBuffer());
    if(recovery.success===false)toast(recovery.error||'An interrupted replay buffer could not be checked.');
    else if(recovery.recoveryFound)toast(recovery.recoveryIndexed
     ?'An interrupted replay was preserved in the Recovery folder and has an MP4 index.'
     :'An interrupted replay was preserved in the Recovery folder, but its MP4 may be incomplete.')
   }catch(error){toast(error?.message||'An interrupted replay buffer could not be checked.')}
  }
  if(typeof window.nativeListClips!=='function')throw new Error('The Clips library is only available in the Y4hrware Clips app.');
  const raw=await window.nativeListClips();
  groups=Array.isArray(raw)?raw:JSON.parse(raw||'[]');
  if(!Array.isArray(groups))throw new Error('The clips library returned an invalid response.');
  libraryState='ready';
  if(activeFolder&&!activeFolder.startsWith('__')&&!groups.some(g=>g.folder===activeFolder))activeFolder='';
  renderFolders();
  render();
  updateStorage()
 }catch(error){
  groups=[];
  libraryState='error';
  renderFolders();
  render();
  toast(error?.message||'Could not load your clips.')
 }
}
function allClips(){return groups.flatMap(group=>(group.clips||[]).map(clip=>({...clip,folder:group.folder})))}
function icon(){return '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M3 7h6l2 2h10v10H3z"/></svg>'}
function folderParent(path){const index=String(path||'').lastIndexOf('/');return index<0?'':path.slice(0,index)}
function childFolders(parent){const prefix=parent?`${parent}/`:'';return [...new Set(groups.map(group=>group.folder).filter(folder=>folder&&folder!==parent&&folder.startsWith(prefix)).map(folder=>{const remainder=folder.slice(prefix.length);return prefix+remainder.split('/')[0]}))].sort((a,b)=>a.localeCompare(b,undefined,{sensitivity:'base'}))}
function enterClipFolder(path){activeFolder=path;selectedFolder='';closeClipDetails();renderFolders();render()}
function folderSvg(){return '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true"><path d="M3.5 7.5a2 2 0 0 1 2-2h5l2 2h6a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2h-13a2 2 0 0 1-2-2z"/><path d="M3.8 10h16"/></svg>'}
function trashSvg(){return '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true"><path d="M4 7h16M10 11v6m4-6v6M6.5 7l.8 13h9.4l.8-13M9 7V4h6v3"/></svg>'}
function plusSvg(){return '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true"><path d="M12 5v14M5 12h14"/></svg>'}
function folderCard(path){
 const clips=allClips().filter(clip=>clip.folder===path),descendants=childFolders(path).length;
 const button=document.createElement('article');button.className=`folder-grid-item ${selectedFolder===path?'selected':''}`;button.tabIndex=0;button.setAttribute('role','group');button.setAttribute('aria-label',`Folder ${path.split('/').pop()}, ${clips.length} ${clips.length===1?'clip':'clips'} and ${descendants} ${descendants===1?'folder':'folders'}`);button.title='Double-click to open folder';
 button.innerHTML=`<span class="folder-grid-icon">${folderSvg()}</span><span class="folder-grid-copy"><b>${esc(folderLabel(path.split('/').pop()))}</b><span>${clips.length} ${clips.length===1?'clip':'clips'} · ${descendants} ${descendants===1?'folder':'folders'}</span></span><button class="folder-delete" type="button" aria-label="Move folder ${esc(path)} to Windows Recycle Bin" title="Delete folder">${trashSvg()}</button>`;
 button.onclick=()=>{selectedFolder=selectedFolder===path?'':path;document.querySelectorAll('.folder-grid-item').forEach(tile=>tile.classList.toggle('selected',tile===button&&selectedFolder===path))};
 button.ondblclick=event=>{if(event.target.closest('.folder-delete'))return;enterClipFolder(path)};
 button.onkeydown=event=>{if(event.target===button&&(event.key==='Enter'||event.key===' ')){event.preventDefault();enterClipFolder(path)}};
 button.querySelector('.folder-delete').onclick=event=>{event.stopPropagation();deleteClipFolder(path)};
 return button
}
function renderFolderLocation(){
 const nav=document.getElementById('folderLocation'),dashboard=document.getElementById('clipDashboard');
 const home=activeFolder==='__home__',favorites=activeFolder==='__favorites__',isFolder=!!activeFolder&&!activeFolder.startsWith('__');
 document.body.classList.toggle('home-mode',home);
 if(dashboard)dashboard.hidden=!home;
 if(!nav)return;
 nav.hidden=home||favorites;
 if(home||favorites){nav.innerHTML='';return}
 const parts=isFolder?activeFolder.split('/'):[];let path='';
 nav.innerHTML=`<button type="button" class="${isFolder?'':'current'}" data-location="">${folderSvg()}<span>All clips</span></button>`+parts.map((part,index)=>{path=path?`${path}/${part}`:part;return `<span class="crumb-separator">›</span><button type="button" class="${index===parts.length-1?'current':''}" data-location="${esc(path)}">${esc(folderLabel(part))}</button>`}).join('')+`<span class="location-spacer"></span><button type="button" class="new-folder" data-new-folder>${plusSvg()}<span>New folder</span></button>`;
 nav.querySelectorAll('[data-location]').forEach(button=>button.onclick=()=>enterClipFolder(button.dataset.location));
 nav.querySelector('[data-new-folder]').onclick=()=>createClipFolder(isFolder?activeFolder:'')
}
function chevronSvg(){return '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m9 6 6 6-6 6"/></svg>'}
function toggleFolderExpanded(folder){
 if(expandedFolders.has(folder))expandedFolders.delete(folder);else expandedFolders.add(folder);
 try{localStorage.setItem('y4h-expanded-folders',JSON.stringify([...expandedFolders]))}catch{}
 renderFolders()
}
function renderFolders(){
 const root=document.getElementById('folders'),all=allClips(),total=all.length;
 if(activeFolder!==lastTreeActive){
  lastTreeActive=activeFolder;
  if(activeFolder&&!activeFolder.startsWith('__')){const parts=activeFolder.split('/');let p='';for(const part of parts){p=p?`${p}/${part}`:part;expandedFolders.add(p)}}
 }
 const countIn=folder=>all.filter(clip=>clip.folder===folder||clip.folder.startsWith(`${folder}/`)).length;
 const row=(folder,depth)=>{
  const children=childFolders(folder),open=children.length>0&&expandedFolders.has(folder),name=folder.split('/').pop();
  return `<div class="frow" style="--depth:${depth}"><button class="chev ${children.length?'':'none'} ${open?'open':''}" type="button" data-toggle="${esc(folder)}" aria-label="${open?'Collapse':'Expand'} ${esc(name)}" aria-expanded="${open}" ${children.length?'':'tabindex="-1" aria-hidden="true"'}>${chevronSvg()}</button><button class="folder ${activeFolder===folder?'active':''}" data-folder="${esc(folder)}" title="${esc(folder)}">${icon()}<b>${esc(folderLabel(name))}</b><small>${countIn(folder)}</small></button></div>`+(open?children.map(child=>row(child,depth+1)).join(''):'')
 };
 root.innerHTML=`<div class="frow"><span class="chev none" aria-hidden="true"></span><button class="folder ${activeFolder==='__home__'?'active':''}" data-folder="__home__"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M3 11 12 3l9 8v9a1 1 0 0 1-1 1h-5v-6H9v6H4a1 1 0 0 1-1-1z"/></svg><b>Home</b><small></small></button></div><div class="frow"><span class="chev none" aria-hidden="true"></span><button class="folder ${activeFolder===''?'active':''}" data-folder=""><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><rect x="3" y="5" width="18" height="14" rx="2"/><path d="m10 9 5 3-5 3z"/></svg><b>All clips</b><small>${total}</small></button></div><div class="frow"><span class="chev none" aria-hidden="true"></span><button class="folder ${activeFolder==='__favorites__'?'active':''}" data-folder="__favorites__"><span class="folder-star">★</span><b>Favorites</b><small>${all.filter(isFavorite).length}</small></button></div><div class="side-section-heading"><span class="side-label">FOLDERS</span><button class="folder-add" type="button" data-create-root="" aria-label="Create folder" title="Create folder">+</button></div>`+childFolders('').map(folder=>row(folder,0)).join('');
 root.querySelectorAll('[data-folder]').forEach(button=>button.onclick=()=>{closeSettings();enterClipFolder(button.dataset.folder)});
 root.querySelectorAll('[data-toggle]').forEach(button=>button.onclick=event=>{event.stopPropagation();toggleFolderExpanded(button.dataset.toggle)});
 root.querySelector('[data-create-root]')?.addEventListener('click',()=>createClipFolder(''));
 syncMobileNav()
}
function render(){
 renderFolderLocation();
 if(activeFolder==='__home__'){renderHome();return}
 const query=document.getElementById('search').value.trim().toLowerCase();
 const dateFilter=document.getElementById('toolbarDateFilter')?.value||'all';
 const maxAgeDays=dateFilter==='day'?1:dateFilter==='week'?7:dateFilter==='month'?30:0;
 const cutoff=maxAgeDays?Date.now()-maxAgeDays*86400000:0;
 const folders=activeFolder==='__favorites__'?[]:childFolders(activeFolder).filter(folder=>!query||folder.split('/').pop().toLowerCase().includes(query));
 let clips=allClips().filter(clip=>
  (activeFolder==='__favorites__'?isFavorite(clip):activeFolder===''||clip.folder===activeFolder)&&
  (!query||String(clip.name||'').toLowerCase().includes(query))&&
  (!cutoff||(Number(clip.modifiedAt)||0)>=cutoff)
 );
 clips.sort(clipSettings.sortOrder==='oldest'?(a,b)=>(a.modifiedAt||0)-(b.modifiedAt||0):clipSettings.sortOrder==='name'?(a,b)=>String(a.name||'').localeCompare(String(b.name||'')):(a,b)=>(b.modifiedAt||0)-(a.modifiedAt||0));
 const pageName=activeFolder==='__favorites__'?'Favorites':folderLabel(activeFolder)||'All clips';
 document.getElementById('pageTitle').textContent=pageName;
 const dashboardTitle=document.querySelector('.dashboard-heading h1');
 if(dashboardTitle)dashboardTitle.textContent=pageName;
 const recentHeading=document.querySelector('.recent-heading h2');
 if(recentHeading)recentHeading.textContent=activeFolder==='__favorites__'?'Favorite clips':activeFolder||(clipSettings.sortOrder==='newest'?'Recent captures':'Clip library');
 document.getElementById('clipCount').textContent=libraryState==='loading'?'Loading your library…':libraryState==='error'?'Library unavailable':`${clips.length} ${clips.length===1?'clip':'clips'}`;
 const total=document.getElementById('libraryTotal');
 if(total)total.textContent=String(allClips().length);
 const grid=document.getElementById('grid');
 grid.classList.toggle('compact-grid',clipSettings.compactGrid);
 grid.classList.toggle('has-folders',folders.length>0);
 const recentCount=document.getElementById('recentCaptureCount');
 if(recentCount)recentCount.textContent=`${clips.length} ${clips.length===1?'clip':'clips'}`;
 grid.innerHTML='';
 if(!clips.length&&!folders.length){
  const hasFilters=!!query||dateFilter!=='all';
  const title=libraryState==='loading'?'Loading your clips…':libraryState==='error'?'Could not load the library':hasFilters?'No clips match these filters.':activeFolder==='__favorites__'?'No favorite clips yet':activeFolder?'This folder is empty':'Your next great moment starts here';
  const message=libraryState==='loading'?'Your saved moments will appear here in a moment.':libraryState==='error'?'Open Y4hrware Clips directly and try again. The library needs the desktop app connection.':hasFilters?'Change the date range or search, or clear the filters to see every clip.':activeFolder==='__favorites__'?'Use the star on a clip to add it to your favorites.':activeFolder?'Import a clip or save a replay into this folder.':'Save a replay with your hotkey, or bring in videos you already have.';
  const actions=libraryState==='error'?'<button class="btn primary" onclick="refresh()">Try again</button>':hasFilters?'<button class="btn" onclick="clearClipFilters()">Clear filters</button>':'<button class="btn primary" onclick="importClips()">Import a clip</button><button class="btn" onclick="nativeOpenClipsFolder()">Open clips folder</button>';
  grid.innerHTML=`<div class="empty ${libraryState==='error'?'error-state':''}"><div class="empty-art"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7"><rect x="3" y="5" width="18" height="14" rx="3"/><path d="m10 9 5 3-5 3z"/></svg></div><h3>${title}</h3><p>${message}</p><div class="empty-actions">${actions}</div></div>`;
  return
 }
 grid.classList.toggle('list-view',viewMode==='list');
 if(folders.length&&clips.length)grid.append(dayHead('Folders',`${folders.length}`));
 folders.forEach(folder=>grid.append(folderCard(folder)));
 detailList=clips.slice();
 const grouped=clipSettings.sortOrder!=='name',perDay=new Map();
 if(grouped)clips.forEach(clip=>perDay.set(dayKey(clip.modifiedAt),(perDay.get(dayKey(clip.modifiedAt))||0)+1));
 let lastDay=null;
 clips.forEach(clip=>{
  if(grouped){const day=dayKey(clip.modifiedAt);if(day!==lastDay){lastDay=day;const n=perDay.get(day);grid.append(dayHead(dayLabel(clip.modifiedAt),`${n} ${n===1?'clip':'clips'}`))}}
  grid.append(card(clip))
 });
 syncMobileNav()
}
function card(clip){
 const el=document.createElement('article');
 el.className='clip';
 el.tabIndex=0;
 el.setAttribute('role','button');
 el.setAttribute('aria-label',`Play ${cleanName(clip.name)}`);
 const preview=clip.thumbnail
  ?`<img src="${esc(clip.thumbnail)}" alt="" loading="lazy" decoding="async"><video muted loop preload="none" src="${url(clip.filename)}"></video>`
  :`<video muted loop preload="none" src="${url(clip.filename)}"></video>`;
 el.innerHTML=`<div class="preview ${clip.thumbnail?'has-hover-video':''}">${preview}<span class="preview-play" aria-hidden="true"><svg viewBox="0 0 24 24" fill="currentColor"><path d="M9 6.5a1 1 0 0 0-1.5.86v9.28a1 1 0 0 0 1.5.86l8-4.64a1 1 0 0 0 0-1.72z"/></svg></span></div><div class="clip-info"><div class="clip-copy"><b class="clip-name" title="Click to rename clip">${esc(cleanName(clip.name))}</b><div class="clip-meta"><span>${esc(clipDate(clip.modifiedAt))}</span><span aria-hidden="true">·</span><span>${bytes(clip.size)}</span>${activeFolder==='__favorites__'&&clip.folder?`<span class="tag">${esc(folderLabel(clip.folder.split('/').pop()))}</span>`:''}</div></div><button class="clip-favorite ${isFavorite(clip)?'active':''}" type="button" aria-label="${isFavorite(clip)?'Remove from favorites':'Add to favorites'}" title="${isFavorite(clip)?'Remove from favorites':'Add to favorites'}"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="m12 3.8 2.55 5.16 5.7.83-4.13 4.02.97 5.68L12 16.81l-5.09 2.68.97-5.68-4.13-4.02 5.7-.83z" fill="${isFavorite(clip)?'currentColor':'none'}" stroke="currentColor" stroke-width="1.6" stroke-linejoin="round"/></svg></button><button class="clip-more" type="button" aria-label="Clip details" title="Clip details"><svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><circle cx="5" cy="12" r="1.7"/><circle cx="12" cy="12" r="1.7"/><circle cx="19" cy="12" r="1.7"/></svg></button></div>`;
 const shareButton=document.createElement('button');
 shareButton.className='clip-share';
 shareButton.type='button';
 shareButton.textContent=sharedClipUrl(clip)?'Copy link':'Upload / Generate link';
 shareButton.disabled=!sharedClipUrl(clip)&&(typeof window.nativeGetClipShareAuthorization!=='function'||typeof window.nativeStartClipShare!=='function');
 shareButton.onclick=async event=>{
  event.stopPropagation();
  shareButton.disabled=true;
  let progressButton=document.getElementById('detailShare'),temporaryProgressButton=false;
  if(!progressButton){progressButton=document.createElement('button');progressButton.id='detailShare';progressButton.hidden=true;document.body.append(progressButton);temporaryProgressButton=true}
  const progressTimer=setInterval(()=>{if(progressButton.textContent)shareButton.textContent=progressButton.textContent},120);
  try{await shareClip(clip)}
  catch(error){toast(error?.message||'Share link could not be copied')}
  finally{clearInterval(progressTimer);if(temporaryProgressButton)progressButton.remove();shareButton.textContent=sharedClipUrl(clip)?'Copy link':'Upload / Generate link';shareButton.disabled=false}
 };
 el.append(shareButton);
 const video=el.querySelector('video');
 if(video){
  el.onmouseenter=()=>{if(clipSettings.hoverPreview){video.classList.add('playing');video.play().catch(()=>{})}};
  el.onmouseleave=()=>{video.classList.remove('playing');video.pause();video.currentTime=0}
 }
 el.onclick=()=>openDetail(clip);
 el.onkeydown=e=>{if(e.target===el&&(e.key==='Enter'||e.key===' ')){e.preventDefault();openDetail(clip)}};
 el.querySelector('.clip-name').onclick=e=>{e.stopPropagation();renameInline(clip,e.currentTarget)};
 el.querySelector('.clip-more').onclick=e=>{e.stopPropagation();openClipDetails(clip)};
 el.querySelector('.clip-favorite').onclick=e=>{e.stopPropagation();setFavorite(clip,!isFavorite(clip));const favorite=isFavorite(clip),button=e.currentTarget;button.classList.toggle('active',favorite);button.querySelector('path').setAttribute('fill',favorite?'currentColor':'none');button.setAttribute('aria-label',favorite?'Remove from favorites':'Add to favorites');button.title=favorite?'Remove from favorites':'Add to favorites';if((activeFolder==='__favorites__'&&!favorite)||activeFolder==='__home__')render()};
 if(!clip.thumbnail)attachFrameThumb(el,clip);
 return el
}
function enhanceClipDashboard(){
 const library=document.getElementById('library');
 if(!library||document.getElementById('clipDashboard'))return;
 const dashboard=document.createElement('section');
 dashboard.id='clipDashboard';
 dashboard.className='clip-dashboard';
 dashboard.innerHTML='<header class="dashboard-heading"><div><h1>Home</h1><p>Capture, replay and manage your clips.</p></div><span id="dashboardLiveStatus" class="dashboard-live"><i></i><b>REPLAY OFF</b></span></header><section class="dashboard-recorder"><div class="dashboard-recorder-heading"><div><h2><i></i>Instant replay recording</h2><p id="dashboardRecorderDetail">Waiting for the recorder.</p><div id="dashboardRecorderStats" class="dashboard-recorder-stats">Checking recorder status…</div></div><button id="dashboardRecorderSettings" class="btn" type="button">Recorder settings</button></div><div id="dashboardActions" class="dashboard-actions"></div></section><div class="dashboard-metrics"><article><span>CAPTURE</span><b id="dashboardCapture">Checking…</b><small id="dashboardCaptureDetail">Current capture source</small></article><article><span>ENCODER</span><b id="dashboardEncoder">Checking…</b><small id="dashboardEncoderDetail">Current video output</small></article><article><span>REPLAY</span><b id="dashboardReplay">Checking…</b><small id="dashboardReplayDetail">Instant replay status</small></article><article><span>STORAGE</span><b id="dashboardStorage">Calculating…</b><small id="dashboardStorageDetail">Local clips library</small></article></div><header class="recent-heading"><h2>Recent captures</h2><span id="recentCaptureCount">0 clips</span><button id="dashboardOpenLibrary" type="button">Open library →</button></header>';
 library.insertBefore(dashboard,library.firstChild);
 document.getElementById('dashboardRecorderSettings').remove();
 document.getElementById('dashboardOpenLibrary').onclick=()=>document.getElementById('grid').scrollIntoView({behavior:'smooth',block:'start'});
 const actions=document.getElementById('dashboardActions');
 actions.innerHTML='<button id="dashboardToggleRecording" class="btn primary" type="button">Start recording</button><button id="dashboardImport" class="btn" type="button">View clips</button>';
 document.getElementById('dashboardToggleRecording').onclick=toggleRecorder;
 document.getElementById('dashboardImport').onclick=()=>document.getElementById('grid').scrollIntoView({behavior:'smooth',block:'start'});
 const toolbarActions=document.getElementById('toolbarActions');
 const replayAction=document.getElementById('saveReplayAction');
 if(toolbarActions){
  toolbarActions.querySelectorAll('button').forEach(button=>{if(button.textContent.trim()==='Recorder')button.textContent='Recorder settings';actions.append(button)});
  toolbarActions.remove()
 }
 if(replayAction)actions.insertBefore(replayAction,document.getElementById('dashboardImport'));
 const welcome=document.getElementById('libraryWelcome');
 if(welcome)welcome.remove();
 const grid=document.getElementById('grid');
 const location=document.getElementById('folderLocation');
 if(grid){if(location)location.after(grid);else dashboard.after(grid)}
}
function updateClipDashboard(statusData){
 const recording=!!statusData?.recording,live=document.getElementById('dashboardLiveStatus');
 if(live){live.classList.toggle('on',recording);live.querySelector('b').textContent=recording?'REPLAY ACTIVE':'REPLAY OFF'}
 document.querySelector('.dashboard-recorder')?.classList.toggle('is-recording',recording);
 const detail=document.getElementById('dashboardRecorderDetail');
 if(detail)detail.textContent=statusData?.error||lastReplaySaveError||(recording&&clipSettings.captureMode==='game'?(statusData.gameDetected?'Active game detected. Only its window is captured.':'Waiting for an active game window. Other apps and the desktop are not captured.'):recording?'Instant replay is recording continuously. Save the last moments whenever you want.':'Turn on instant replay to keep your latest moments ready to save.');
 const stats=document.getElementById('dashboardRecorderStats');
 if(stats){
  const values=[];
  if(recording){values.push(`${statusData.fps||fps.value} FPS`,`${bytes(statusData.bufferBytes||0)} buffer`,formatRecorderDuration(statusData.elapsedMs)+' elapsed')}
  if(statusData?.diskSpaceAvailable)values.push(`${bytes(statusData.availableDiskBytes)} free`);
  stats.textContent=values.length?values.join('  ·  '):statusData?.error?'Recorder error':typeof window.nativeClipRecordingStatus==='function'?'Recorder is currently off':'Open the Y4hrware Clips app to connect the recorder'
 }
 const capture=document.getElementById('dashboardCapture');
 const captureDetail=document.getElementById('dashboardCaptureDetail');
 if(capture){capture.textContent=clipSettings.captureMode==='game'?'Auto game':'Full screen'}
 if(captureDetail)captureDetail.textContent=clipSettings.captureMode==='game'?'Captures only the game window; never the desktop':'Captures the full display';
 const encoder=document.getElementById('dashboardEncoder');
 const encoderDetail=document.getElementById('dashboardEncoderDetail');
 if(encoder)encoder.textContent=recording?`H.264 · ${statusData.width||0}×${statusData.height||0}`:'Not recording';
 if(encoderDetail)encoderDetail.textContent=recording?'Windows Media Foundation':'H.264 video output';
 const replay=document.getElementById('dashboardReplay');
 if(replay)replay.textContent=replaySaving?'Saving replay':recording?'Enabled':'Off';
 const replayDetail=document.getElementById('dashboardReplayDetail');
 if(replayDetail)replayDetail.textContent=replaySaving?'Saving the current buffer':`Last ${document.getElementById('seconds').value||30} seconds`;
 const toggle=document.getElementById('dashboardToggleRecording');
 if(toggle){
  toggle.textContent=recording?'Disable replay':'Start recording';
  toggle.classList.toggle('primary',!recording);
  toggle.disabled=typeof window.nativeClipRecordingStatus!=='function'||typeof window.nativeStartClipRecording!=='function'||typeof window.nativeStopClipRecording!=='function'
 }
 const saveAction=document.getElementById('saveReplayAction');
 if(saveAction){saveAction.disabled=replaySaving||!recording||typeof window.nativeSaveReplayClip!=='function';saveAction.textContent=replaySaving?`Saving ${Math.max(0,Math.min(99,Number(window._replayProgress||0)))}%`:recording?`Save replay · ${document.getElementById('hotkey').textContent}`:'Save replay'}
 for(const button of document.querySelectorAll('#dashboardActions button')){
  if(button.id==='dashboardToggleRecording'||button.id==='saveReplayAction')continue;
  if(button.textContent.trim()==='Import')button.disabled=typeof window.nativePickClips!=='function'||typeof window.nativeImportClip!=='function';
  else if(button.textContent.trim()==='Open folder')button.disabled=typeof window.nativeOpenClipsFolder!=='function';
  else if(button.textContent.trim()==='Recorder settings')button.disabled=typeof window.nativeLoadClipSettings!=='function'||typeof window.nativeSaveClipSettings!=='function';
 }
}
function renameInline(clip,label){const input=document.createElement('input');input.className='rename';input.value=cleanName(clip.name);label.replaceWith(input);input.focus();input.select();let done=false,saving=false;const finish=async save=>{if(done||saving)return;const name=input.value.trim();if(!save||!name||name===cleanName(clip.name)){done=true;return render()}saving=true;try{await renameClipFile(clip,name);done=true;toast('Clip renamed');render()}catch(error){saving=false;input.focus();input.select();toast(error?.message||'Rename failed',7000,true)}};input.onclick=e=>e.stopPropagation();input.addEventListener('keydown',e=>{if(e.key==='Enter'||e.code==='Enter'||e.keyCode===13){e.preventDefault();e.stopImmediatePropagation();finish(true)}else if(e.key==='Escape'){e.preventDefault();e.stopImmediatePropagation();finish(false)}},true);input.onblur=()=>{if(!saving)finish(true)}}
function openDetail(clip){
 clipPlayerCleanup?.();
 bulkSelectedClipPaths.clear();
 document.querySelectorAll('.clip-select:checked').forEach(checkbox=>{checkbox.checked=false;checkbox.closest('.clip')?.classList.remove('is-selected')});
 updateClipBulkActions();
 activeClip=clip;
 document.getElementById('library').classList.add('detail-open');
 const root=document.getElementById('detail');
 root.classList.add('open');
 const folders=groups.filter(group=>group.folder!==clip.folder);
 root.innerHTML=`<div class="player clip-player-root" id="clipPlayerRoot">
  ${detailBarHtml(clip)}
  <div class="clip-player-stage" id="clipPlayerStage">
   <video id="clipPlayerVideo" src="${esc(url(clip.filename))}" playsinline preload="metadata"></video>
   <button class="clip-player-center is-play" id="clipCenterPlay" type="button" aria-label="Play video" title="Play or pause" disabled>
    <svg id="clipCenterPlayIcon" viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><path d="M9.5 7.5 17.5 12 9.5 16.5Z"></path></svg>
   </button>
  </div>
  <section class="clip-player-controls" aria-label="Video controls">
   <div class="clip-player-timeline">
    <span class="clip-player-timecode"><span id="clipPlayerCurrentTime">00:00</span> / <span id="clipPlayerDuration">00:00</span></span>
    <label class="sr-only" for="clipPlayerSeek">Playback position</label>
    <input class="clip-player-seek" id="clipPlayerSeek" type="range" min="0" max="0" step="0.05" value="0" disabled>
   </div>
   <div class="clip-player-control-footer">
    <div class="clip-player-transport">
     <div class="clip-player-transport-main" role="group" aria-label="Playback transport">
      <button class="clip-player-control-button clip-player-play" id="clipPlayerPlay" type="button" aria-label="Play video" title="Play or pause (Space)" disabled>
       <svg id="clipPlayerPlayIcon" viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><path d="M9.5 7.5 17.5 12 9.5 16.5Z"></path></svg>
       <span id="clipPlayerPlayLabel">Play</span>
      </button>
      <button class="clip-player-control-button clip-player-stop" id="clipPlayerStop" type="button" aria-label="Stop playback" title="Stop and return to the beginning" disabled>
       <svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><rect x="7" y="7" width="10" height="10" rx="1.8"></rect></svg>
      </button>
     </div>
     <div class="clip-player-step-group" role="group" aria-label="Time and frame stepping">
      <button class="clip-player-control-button" id="clipPlayerBackFive" type="button" aria-label="Back 5 seconds" title="Back 5 seconds (J)" disabled>
       <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M3 12a9 9 0 1 0 3-6.7L3 8"></path><path d="M3 3v5h5"></path></svg><span>−5s</span>
      </button>
      <button class="clip-player-control-button" id="clipPlayerBackFrame" type="button" aria-label="Back approximately one frame" title="Approximate frame step" disabled>
       <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m14 18-6-6 6-6"></path></svg><span>−1f</span>
      </button>
      <button class="clip-player-control-button" id="clipPlayerForwardFrame" type="button" aria-label="Forward approximately one frame" title="Approximate frame step" disabled>
       <span>+1f</span><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m10 6 6 6-6 6"></path></svg>
      </button>
      <button class="clip-player-control-button" id="clipPlayerForwardFive" type="button" aria-label="Forward 5 seconds" title="Forward 5 seconds (L)" disabled>
       <span>+5s</span><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M21 12a9 9 0 1 1-3-6.7L21 8"></path><path d="M21 3v5h-5"></path></svg>
      </button>
     </div>
    </div>
    <div class="clip-player-options">
     <div class="clip-player-speed-wrap" id="clipPlayerSpeedWrap">
      <button class="clip-player-speed-trigger" id="clipPlayerSpeedTrigger" type="button" aria-label="Playback speed" aria-haspopup="true" aria-expanded="false" aria-controls="clipPlayerSpeedMenu" disabled>
       <span class="clip-player-speed-label">Speed</span><span class="clip-player-speed-value" id="clipPlayerSpeedValue">1×</span>
       <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m6 9 6 6 6-6"></path></svg>
      </button>
      <div class="clip-player-speed-menu" id="clipPlayerSpeedMenu" role="dialog" aria-label="Playback speed" hidden>
       <div class="clip-player-speed-menu-head">
        <span class="clip-player-speed-menu-title">Playback speed</span>
        <span class="clip-player-speed-live" id="clipPlayerSpeedLive">1.00×</span>
        <button class="clip-player-speed-reset" id="clipPlayerSpeedReset" type="button" title="Reset to 1×">1×</button>
       </div>
       <div class="clip-player-speed-slider-wrap">
        <input class="clip-player-speed-slider" id="clipPlayerSpeedSlider" type="range" min="0.01" max="2" step="0.01" value="1" aria-label="Playback speed slider">
        <div class="clip-player-speed-range"><span>0.01×</span><span>1×</span><span>2×</span></div>
       </div>
       <div class="clip-player-speed-presets" role="group" aria-label="Speed presets">
        <button class="clip-player-speed-preset" type="button" data-speed="0.01" aria-pressed="false">0.01×</button>
        <button class="clip-player-speed-preset" type="button" data-speed="0.1" aria-pressed="false">0.1×</button>
        <button class="clip-player-speed-preset" type="button" data-speed="0.25" aria-pressed="false">0.25×</button>
        <button class="clip-player-speed-preset" type="button" data-speed="0.5" aria-pressed="false">0.5×</button>
        <button class="clip-player-speed-preset" type="button" data-speed="0.75" aria-pressed="false">0.75×</button>
        <button class="clip-player-speed-preset active" type="button" data-speed="1" aria-pressed="true">1×</button>
        <button class="clip-player-speed-preset" type="button" data-speed="1.5" aria-pressed="false">1.5×</button>
        <button class="clip-player-speed-preset" type="button" data-speed="2" aria-pressed="false">2×</button>
       </div>
      </div>
     </div>
     <div class="clip-player-volume" role="group" aria-label="Volume controls">
      <button class="clip-player-control-button clip-player-mute" id="clipPlayerMute" type="button" aria-label="Mute video" title="Mute (M)" disabled>
       <svg id="clipPlayerVolumeIcon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
        <polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"></polygon><path d="M15.54 8.46a5 5 0 0 1 0 7.07"></path><path d="M19.07 4.93a10 10 0 0 1 0 14.14"></path>
       </svg>
      </button>
      <input class="clip-player-volume-slider" id="clipPlayerVolume" type="range" min="0" max="1" step="0.05" value="0.8" aria-label="Volume" disabled>
      <output class="clip-player-volume-value" id="clipPlayerVolumeValue">80%</output>
     </div>
     <button class="btn clip-player-fullscreen" id="clipPlayerFullscreen" type="button" aria-label="Fullscreen" title="Enter fullscreen" disabled>
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M8 3H5a2 2 0 0 0-2 2v3"></path><path d="M21 8V5a2 2 0 0 0-2-2h-3"></path><path d="M3 16v3a2 2 0 0 0 2 2h3"></path><path d="M16 21h3a2 2 0 0 0 2-2v-3"></path></svg><span>Fullscreen</span>
     </button>
    </div>
   </div>
   <div class="clip-player-bottom"><span class="clip-player-status" id="clipPlayerStatus" role="status">Waiting for video</span><span class="clip-player-shortcuts">Space play · J/L ±5s · ←/→ frame · M mute · F fullscreen</span></div>
  </section>
 </div>
 <aside class="detail-side clip-details-panel" aria-label="Clip details">
  <div class="clip-details-heading">
   <h3>Clip details</h3>
   <button class="clip-details-favorite" id="clipPlayerFavorite" type="button" aria-label="Add to favorites" aria-pressed="false" title="Add to favorites" onclick="togglePlayerFavorite()">
    <svg id="clipPlayerFavoriteIcon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polygon points="12 2.8 14.95 8.78 21.55 9.74 16.77 14.4 17.9 20.98 12 17.87 6.1 20.98 7.23 14.4 2.45 9.74 9.05 8.78 12 2.8"></polygon></svg>
   </button>
  </div>
  <h3 class="clip-details-name">${esc(cleanName(clip.name))}</h3>
  <p class="clip-details-subtitle">${esc(clipDate(clip.modifiedAt))}</p>
  <div class="clip-details-divider"></div>
  <dl class="clip-details-list">
   <div><dt>Duration</dt><dd id="clipPlayerDetailDuration">—</dd></div>
   <div><dt>Resolution</dt><dd id="clipPlayerResolution">—</dd></div>
   <div><dt>File size</dt><dd>${bytes(clip.size)}</dd></div>
   <div><dt>Location</dt><dd>${esc(clip.folder||'Local clips')}</dd></div>
  </dl>
  <div class="clip-details-divider"></div>
  <label class="field clip-details-name-field">Display name<input class="clip-details-name-input" id="detailName" value="${esc(cleanName(clip.name))}"></label>
  <div class="detail-actions clip-details-actions">
   <button class="btn" type="button" onclick="saveDetailName()">Save display name</button>
   <button id="detailShare" class="btn primary" type="button" onclick="shareClip(activeClip)">${sharedClipUrl(clip)?'Copy share link':'Share clip'}</button>
   ${sharedClipUrl(clip)?'<button id="detailUnshare" class="btn danger" type="button" onclick="unshareClip(activeClip)">Stop sharing</button>':''}
  </div>
  <div class="clip-details-folder-actions">${moveLocationHtml(clip)}
  </div>
  <div class="clip-details-divider"></div>
  <button class="btn danger clip-details-trash" type="button" onclick="trashClip()">Move to trash</button>
 </aside>`;
 syncAllStyledSelects(root);
 root.querySelectorAll('.crumbs [data-path]').forEach(button=>button.onclick=()=>leaveDetailTo(button.dataset.path));
 setupClipPlayerControls();
 syncPlayerFavoriteButton();
 decorateDetail(clip);
}
function setupClipPlayerControls(){
 const root=document.getElementById('clipPlayerRoot'),video=document.getElementById('clipPlayerVideo');
 if(!root||!video)return;
 const seek=document.getElementById('clipPlayerSeek'),play=document.getElementById('clipPlayerPlay'),stop=document.getElementById('clipPlayerStop');
 const frameBack=document.getElementById('clipPlayerBackFrame'),frameForward=document.getElementById('clipPlayerForwardFrame');
 const backFive=document.getElementById('clipPlayerBackFive'),forwardFive=document.getElementById('clipPlayerForwardFive');
 const speedWrap=document.getElementById('clipPlayerSpeedWrap'),speedTrigger=document.getElementById('clipPlayerSpeedTrigger');
 const speedMenu=document.getElementById('clipPlayerSpeedMenu'),speedSlider=document.getElementById('clipPlayerSpeedSlider');
 const speedValue=document.getElementById('clipPlayerSpeedValue'),speedLive=document.getElementById('clipPlayerSpeedLive');
 const speedReset=document.getElementById('clipPlayerSpeedReset'),speedPresets=[...root.querySelectorAll('.clip-player-speed-preset')];
 const volume=document.getElementById('clipPlayerVolume'),mute=document.getElementById('clipPlayerMute');
 const fullscreen=document.getElementById('clipPlayerFullscreen'),stage=document.getElementById('clipPlayerStage');
 const status=document.getElementById('clipPlayerStatus'),currentTime=document.getElementById('clipPlayerCurrentTime');
 const duration=document.getElementById('clipPlayerDuration'),volumeValue=document.getElementById('clipPlayerVolumeValue');
 const detailDuration=document.getElementById('clipPlayerDetailDuration'),resolution=document.getElementById('clipPlayerResolution');
 const volumeIcon=document.getElementById('clipPlayerVolumeIcon'),centerPlay=document.getElementById('clipCenterPlay');
 const centerPlayIcon=document.getElementById('clipCenterPlayIcon'),playIcon=document.getElementById('clipPlayerPlayIcon');
 const playLabel=document.getElementById('clipPlayerPlayLabel');
 const fullscreenLabel=fullscreen.querySelector('span');
 let lastAudibleVolume=0.8;
 let currentSpeed=1;
 const formatTime=value=>{
  if(!Number.isFinite(value)||value<0)return '00:00';
  const total=Math.floor(value),hours=Math.floor(total/3600),minutes=Math.floor((total%3600)/60),seconds=total%60;
  return hours?`${String(hours).padStart(2,'0')}:${String(minutes).padStart(2,'0')}:${String(seconds).padStart(2,'0')}`:`${String(minutes).padStart(2,'0')}:${String(seconds).padStart(2,'0')}`;
 };
 const canPlay=()=>Number.isFinite(video.duration)&&video.duration>0;
 const frameRate=Math.max(1,Number(clipSettings.fps)||Number(document.getElementById('fps')?.value)||60);
 frameBack.title=frameForward.title=`Approximate frame step based on recorder setting (${frameRate} FPS)`;
 frameBack.setAttribute('aria-label',`Back approximately one frame (${frameRate} FPS)`);
 frameForward.setAttribute('aria-label',`Forward approximately one frame (${frameRate} FPS)`);
 const formatSpeed=value=>`${value<0.1?value.toFixed(2):Number(value.toFixed(2))}×`;
 const setPlayIcons=paused=>{
  playIcon.innerHTML=paused?'<path d="M9.5 7.5 17.5 12 9.5 16.5Z"></path>':'<rect x="7" y="6" width="3.5" height="12" rx="1"></rect><rect x="13.5" y="6" width="3.5" height="12" rx="1"></rect>';
  centerPlayIcon.innerHTML=paused?'<path d="M9.5 7.5 17.5 12 9.5 16.5Z"></path>':'<rect x="7" y="6" width="3.5" height="12" rx="1"></rect><rect x="13.5" y="6" width="3.5" height="12" rx="1"></rect>';
 };
 const updateSpeedPresentation=()=>{
  speedValue.textContent=formatSpeed(currentSpeed);
  speedLive.textContent=`${currentSpeed.toFixed(2)}×`;
  speedSlider.value=String(currentSpeed);
  speedPresets.forEach(button=>{
   const active=Math.abs(Number(button.dataset.speed)-currentSpeed)<0.001;
   button.classList.toggle('active',active);
   button.setAttribute('aria-pressed',String(active));
  });
 };
 const toggleSpeedMenu=force=>{
  const open=typeof force==='boolean'?force:speedMenu.hidden;
  if(open&&!canPlay())return;
  speedMenu.hidden=!open;
  speedTrigger.setAttribute('aria-expanded',String(open));
 };
 const applySpeed=value=>{
  const next=Number(value);
  if(!Number.isFinite(next)||next<0.01||next>2){
   toast('Choose a playback speed between 0.01× and 2×.',5000,true);
   updateSpeedPresentation();
   return;
  }
  try{video.playbackRate=next}
  catch(error){
   updateSpeedPresentation();
   toast(error?.message||'Playback speed could not be changed.',5000,true);
   return;
  }
  currentSpeed=next;
  updateSpeedPresentation();
 };
 const setVolumeIcon=muted=>{
  volumeIcon.innerHTML=muted
   ?'<polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"></polygon><line x1="23" y1="9" x2="17" y2="15"></line><line x1="17" y1="9" x2="23" y2="15"></line>'
   :'<polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"></polygon><path d="M15.54 8.46a5 5 0 0 1 0 7.07"></path><path d="M19.07 4.93a10 10 0 0 1 0 14.14"></path>';
 };
 const syncFullscreen=()=>{
  const isFullscreen=document.fullscreenElement===root;
  fullscreenLabel.textContent=isFullscreen?'Exit fullscreen':'Fullscreen';
  fullscreen.setAttribute('aria-label',isFullscreen?'Exit fullscreen':'Fullscreen');
  fullscreen.title=isFullscreen?'Exit fullscreen':'Enter fullscreen';
 };
 const sync=()=>{
  const ready=canPlay();
  [seek,play,stop,frameBack,frameForward,backFive,forwardFive,speedTrigger,volume,mute,fullscreen,centerPlay].forEach(control=>{control.disabled=!ready});
  if(!ready){speedMenu.hidden=true;speedTrigger.setAttribute('aria-expanded','false')}
  const paused=video.paused||video.ended;
  playLabel.textContent=paused?'Play':'Pause';
  play.setAttribute('aria-label',paused?'Play video':'Pause video');
  centerPlay.setAttribute('aria-label',paused?'Play video':'Pause video');
  setPlayIcons(paused);
  centerPlay.classList.toggle('is-play',paused);
  centerPlay.setAttribute('aria-label',paused?'Play video':'Pause video');
  stage.classList.toggle('paused',paused);
  stage.classList.toggle('has-video',ready);
  if(ready){
   seek.max=String(video.duration);
   seek.value=String(video.currentTime);
   currentTime.textContent=formatTime(video.currentTime);
   duration.textContent=formatTime(video.duration);
   detailDuration.textContent=formatTime(video.duration);
   resolution.textContent=video.videoWidth&&video.videoHeight?`${video.videoWidth} × ${video.videoHeight}`:'—';
   status.textContent=video.ended?'Playback complete':paused?'Ready to play':'Playing';
  }else if(video.error){
   detailDuration.textContent='—';
   resolution.textContent='—';
   status.textContent='This video could not be played';
  }else{
   detailDuration.textContent='—';
   resolution.textContent='—';
   status.textContent='Waiting for video';
  }
  const muted=video.muted||video.volume===0;
  mute.setAttribute('aria-label',muted?'Unmute video':'Mute video');
  mute.title=muted?'Unmute (M)':'Mute (M)';
  mute.classList.toggle('is-muted',muted);
  setVolumeIcon(muted);
  volume.value=String(video.muted?0:video.volume);
  volumeValue.textContent=`${Math.round(Number(volume.value)*100)}%`;
  updateSpeedPresentation();
  syncFullscreen();
 };
 const togglePlayback=()=>{
  if(!canPlay())return;
  if(video.paused||video.ended){
   if(video.ended)video.currentTime=0;
   const result=video.play();
   result?.catch(error=>{status.textContent='Playback failed';toast(error?.message||'Video playback could not start.',5000,true)});
  }else video.pause();
 };
 const stepFrame=direction=>{
  if(!canPlay())return;
  video.pause();
  video.currentTime=Math.max(0,Math.min(video.duration,video.currentTime+direction/frameRate));
 };
 const onKeyDown=event=>{
  if(event.key==='Escape'&&!speedMenu.hidden){toggleSpeedMenu(false);speedTrigger.focus();event.preventDefault();return}
  if(event.altKey||event.ctrlKey||event.metaKey||!root.isConnected)return;
  if(event.target instanceof HTMLInputElement||event.target instanceof HTMLSelectElement||event.target instanceof HTMLTextAreaElement||event.target instanceof HTMLButtonElement)return;
  if(event.code==='Space'){event.preventDefault();togglePlayback()}
  else if(event.key==='ArrowLeft'){event.preventDefault();stepFrame(-1)}
  else if(event.key==='ArrowRight'){event.preventDefault();stepFrame(1)}
  else if(event.key.toLowerCase()==='j'&&canPlay())video.currentTime=Math.max(0,video.currentTime-5);
  else if(event.key.toLowerCase()==='l'&&canPlay())video.currentTime=Math.min(video.duration,video.currentTime+5);
  else if(event.key.toLowerCase()==='m'&&canPlay())mute.click();
 };
 video.volume=0.8;
 video.muted=false;
 play.addEventListener('click',togglePlayback);
 centerPlay.addEventListener('click',togglePlayback);
 stop.addEventListener('click',()=>{if(!canPlay())return;video.pause();video.currentTime=0});
 frameBack.addEventListener('click',()=>stepFrame(-1));
 frameForward.addEventListener('click',()=>stepFrame(1));
 backFive.addEventListener('click',()=>{if(canPlay())video.currentTime=Math.max(0,video.currentTime-5)});
 forwardFive.addEventListener('click',()=>{if(canPlay())video.currentTime=Math.min(video.duration,video.currentTime+5)});
 seek.addEventListener('input',()=>{if(canPlay())video.currentTime=Number(seek.value)});
 speedTrigger.addEventListener('click',()=>toggleSpeedMenu());
 speedSlider.addEventListener('input',()=>applySpeed(speedSlider.value));
 speedPresets.forEach(button=>button.addEventListener('click',()=>applySpeed(button.dataset.speed)));
 speedReset.addEventListener('click',()=>applySpeed(1));
 speedWrap.addEventListener('click',event=>event.stopPropagation());
 const onDocumentClick=event=>{if(!speedWrap.contains(event.target))toggleSpeedMenu(false)};
 document.addEventListener('click',onDocumentClick);
 stage.addEventListener('click',event=>{
  if(!canPlay()||!(event.target instanceof Element)||event.target.closest('button,input,select,a'))return;
  togglePlayback();
 });
 volume.addEventListener('input',()=>{
  const nextVolume=Number(volume.value);
  video.volume=nextVolume;
  video.muted=nextVolume===0;
  if(nextVolume>0)lastAudibleVolume=nextVolume;
  sync();
 });
 mute.addEventListener('click',()=>{
  if(video.muted||video.volume===0){if(video.volume===0)video.volume=lastAudibleVolume;video.muted=false}
  else{lastAudibleVolume=video.volume;video.muted=true}
  sync();
 });
 fullscreen.addEventListener('click',()=>{
  if(document.fullscreenElement){document.exitFullscreen()?.catch(error=>toast(error?.message||'Could not exit fullscreen.',5000,true));return}
  if(!root.requestFullscreen){toast('Fullscreen is not available in this window.',5000,true);return}
  root.requestFullscreen().catch(error=>toast(error?.message||'Fullscreen could not be opened.',5000,true));
 });
 ['loadedmetadata','durationchange','timeupdate','seeked','play','pause','ended','volumechange','error'].forEach(type=>video.addEventListener(type,sync));
 video.addEventListener('loadedmetadata',()=>applySpeed(currentSpeed));
 document.addEventListener('keydown',onKeyDown);
 document.addEventListener('fullscreenchange',sync);
 updateSpeedPresentation();
 clipPlayerCleanup=()=>{
  document.removeEventListener('keydown',onKeyDown);
  document.removeEventListener('click',onDocumentClick);
  document.removeEventListener('fullscreenchange',sync);
  if(document.fullscreenElement===root)document.exitFullscreen()?.catch(error=>toast(error?.message||'Could not exit fullscreen.',5000,true));
  video.pause();
  video.removeAttribute('src');
  video.load();
  clipPlayerCleanup=null;
 };
 sync();
}
function closeDetail(){clipPlayerCleanup?.();document.getElementById('detail').classList.remove('open');document.getElementById('detail').innerHTML='';document.getElementById('library').classList.remove('detail-open');activeClip=null}
function syncPlayerFavoriteButton(){
 const button=document.getElementById('clipPlayerFavorite'),icon=document.getElementById('clipPlayerFavoriteIcon');
 if(!button||!icon||!activeClip)return;
 const favorite=isFavorite(activeClip),label=favorite?'Remove from favorites':'Add to favorites';
 button.classList.toggle('active',favorite);
 button.setAttribute('aria-label',label);
 button.setAttribute('aria-pressed',String(favorite));
 button.title=label;
 icon.setAttribute('fill',favorite?'currentColor':'none');
}
function togglePlayerFavorite(){
 if(!activeClip)return;
 const favorite=!isFavorite(activeClip);
 setFavorite(activeClip,favorite);
 syncPlayerFavoriteButton();
 if(activeFolder==='__favorites__'&&!favorite){closeDetail();render()}
}
function openClipDetails(clip){
 activeDetailsClip=clip;
 const modal=document.getElementById('clipDetailsModal'),root=document.getElementById('clipDetailsContent');
 const parts=String(clip.folder||'').split('/').filter(Boolean),shared=!!sharedClipUrl(clip),favorite=isFavorite(clip);
 const icon=path=>`<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${path}</svg>`;
 root.innerHTML=`<div class="qd-media" id="qdMedia"><video src="${esc(url(clip.filename))}#t=0.1" preload="metadata" playsinline></video><button class="qd-play" type="button" aria-label="Play clip"><svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><path d="M8 5v14l11-7z"/></svg></button><span class="qd-time" id="qdTime">0:00</span><div class="qd-bar" id="qdBarTrack"><i id="qdBar"></i></div></div>
<div class="clip-detail-info qd-info"><header class="qd-head"><div class="qd-title"><h3>${esc(cleanName(clip.name))}</h3><p>${esc(clipDate(clip.modifiedAt))} · ${bytes(clip.size)}</p></div><div class="qd-head-actions"><button id="detailsFavorite" class="qd-icon${favorite?' active':''}" type="button" aria-pressed="${favorite}" title="${favorite?'Remove from favorites':'Add to favorites'}" onclick="toggleDetailsFavorite()">${icon('<path d="m12 3.8 2.55 5.16 5.7.83-4.13 4.02.97 5.68L12 16.81l-5.09 2.68.97-5.68-4.13-4.02 5.7-.83z"/>')}</button><button class="qd-icon" type="button" aria-label="Close" title="Close (Esc)" onclick="closeClipDetails()">${icon('<path d="M6 6l12 12M18 6 6 18"/>')}</button></div></header>
<nav class="qd-path" aria-label="Folder">${folderSvg()}<span>${parts.length?parts.map(part=>`<b>${esc(folderLabel(part))}</b>`).join('<i>›</i>'):'<b>Library</b>'}</span></nav>
<dl class="qd-list"><div><dt>File</dt><dd>${esc(clip.name||'')}</dd></div><div><dt>Location</dt><dd class="qd-copy"><span>${esc(clip.filename||'')}</span><button class="qd-mini" type="button" data-copy-path>Copy</button></dd></div></dl>
<div class="qd-actions"><button class="btn primary" type="button" data-open-full>Open full view</button><button id="detailShare" class="btn" type="button" onclick="shareClip(activeDetailsClip)">${shared?'Copy share link':'Share clip'}</button>${shared?'<button id="detailUnshare" class="btn" type="button" onclick="unshareClip(activeDetailsClip)">Stop sharing</button>':''}${moveLocationHtml(clip)}<button class="btn danger" type="button" onclick="trashClip()">Move to trash</button></div></div>`;
 const video=root.querySelector('video'),media=root.querySelector('#qdMedia'),bar=root.querySelector('#qdBar'),time=root.querySelector('#qdTime');
 const fmt=value=>{value=Math.max(0,Math.floor(value||0));return `${Math.floor(value/60)}:${String(value%60).padStart(2,'0')}`};
 const sync=()=>{const duration=video.duration,known=Number.isFinite(duration)&&duration>0;media.classList.toggle('is-playing',!video.paused&&!video.ended);bar.style.width=known?`${Math.min(100,video.currentTime/duration*100)}%`:'0%';time.textContent=known?`${fmt(video.currentTime)} / ${fmt(duration)}`:fmt(video.currentTime)};
 ['timeupdate','play','pause','ended','loadedmetadata','durationchange','seeked'].forEach(name=>video.addEventListener(name,sync));
 media.addEventListener('click',()=>{video.paused?video.play().catch(()=>{}):video.pause()});
 root.querySelector('#qdBarTrack').addEventListener('click',event=>{
  event.stopPropagation();
  const rect=event.currentTarget.getBoundingClientRect(),duration=video.duration;
  if(Number.isFinite(duration)&&duration>0)video.currentTime=Math.min(1,Math.max(0,(event.clientX-rect.left)/rect.width))*duration
 });
 root.querySelector('[data-open-full]').onclick=()=>{closeClipDetails();openDetail(clip)};
 root.querySelector('[data-copy-path]').onclick=async event=>{event.stopPropagation();try{await navigator.clipboard.writeText(clip.filename||'');toast('Path copied')}catch{toast('Could not copy the path')}};
 document.getElementById('moveLocation')?.addEventListener('click',()=>openMovePicker(clip));
 sync();modal.classList.add('open')
}
function closeClipDetails(){const modal=document.getElementById('clipDetailsModal');if(modal)modal.classList.remove('open');const video=document.querySelector('#clipDetailsContent video');if(video)video.pause();activeDetailsClip=null}
function toggleDetailsFavorite(){if(!activeDetailsClip)return;setFavorite(activeDetailsClip,!isFavorite(activeDetailsClip));const button=document.getElementById('detailsFavorite');if(button){const on=isFavorite(activeDetailsClip);button.classList.toggle('active',on);button.setAttribute('aria-pressed',String(on));button.title=on?'Remove from favorites':'Add to favorites'}if(activeFolder==='__favorites__'&&!isFavorite(activeDetailsClip))closeClipDetails();render()}
async function saveDetailName(){const name=document.getElementById('detailName').value.trim();if(!name||!activeClip)return;try{await renameClipFile(activeClip,name);closeDetail();render()}catch(error){toast(error?.message||'Rename failed')}}
async function moveClip(){const clip=activeDetailsClip||activeClip,folder=document.getElementById('moveFolder')?.value;if(!folder||!clip)return;const oldPath=clip.filename,result=reply(await nativeMoveClip({path:oldPath,destFolder:folder}));if(result.success===false)return toast(result.error||'Clip could not be moved');if(result.path)replaceClipPath(oldPath,result.path);closeClipDetails();closeDetail();await refresh();toast('Clip moved')}
async function trashClip(){const clip=activeDetailsClip||activeClip;if(!clip||!confirm('Move this clip to trash?'))return;const result=reply(await nativeDeleteClip({path:clip.filename}));if(result.success===false)return toast(result.error||'Clip could not be moved to trash');favoriteClipPaths.delete(clip.filename);localStorage.setItem('y4h-favorite-clips',JSON.stringify([...favoriteClipPaths]));delete clipShareLinks[clip.filename];localStorage.setItem('y4h-clip-share-links',JSON.stringify(clipShareLinks));closeClipDetails();closeDetail();await refresh();toast('Clip moved to trash')}
const shareWait=ms=>new Promise(resolve=>setTimeout(resolve,ms));
async function copyText(value){if(navigator.clipboard?.writeText)return navigator.clipboard.writeText(value);const input=document.createElement('textarea');input.value=value;input.style.position='fixed';input.style.opacity='0';document.body.appendChild(input);input.select();document.execCommand('copy');input.remove()}
async function shareClip(clip){if(!clip)return;const existing=sharedClipUrl(clip);if(existing){await copyText(existing);const existingButton=document.getElementById('detailShare');if(existingButton)existingButton.textContent='Copy link';return toast('Share link copied')}if(typeof nativeGetClipShareAuthorization!=='function'||typeof nativeStartClipShare!=='function')return toast('Clip sharing is unavailable');const button=document.getElementById('detailShare');if(button?.disabled)return;if(button){button.disabled=true;button.textContent='Preparing upload...'}try{const auth=reply(await nativeGetClipShareAuthorization());if(auth.success===false)throw new Error(auth.error);const headers={'Content-Type':'application/json',Authorization:`Bearer ${auth.token}`};const signatureResponse=await fetch(`${auth.server}/api/clips/upload-signature`,{method:'POST',headers,body:JSON.stringify({filename:clip.name,size:Number(clip.size)})});const signature=await signatureResponse.json().catch(()=>({}));if(!signatureResponse.ok)throw new Error(signature.error||'Upload authorization failed');const started=reply(await nativeStartClipShare({path:clip.filename,cloudName:signature.cloudName,apiKey:signature.apiKey,publicId:signature.publicId,timestamp:String(signature.timestamp),signature:signature.signature}));if(started.success===false||!started.jobId)throw new Error(started.error||'Upload could not start');let result;do{await shareWait(350);result=reply(await nativeClipShareStatus({jobId:started.jobId}));if(result.success===false)throw new Error(result.error||'Upload status failed');if(button)button.textContent=`Uploading ${Math.max(0,Math.min(100,Number(result.progress||0)))}%`}while(!result.finished);if(result.failed||!result.url)throw new Error(result.message||'Upload failed');const registrationResponse=await fetch(`${auth.server}/api/clips/register`,{method:'POST',headers,body:JSON.stringify({publicId:signature.publicId,filename:clip.name})});const registration=await registrationResponse.json().catch(()=>({}));if(!registrationResponse.ok||!registration.url)throw new Error(registration.error||'Share link could not be created');rememberClipShareUrl(clip,registration.url);await copyText(registration.url);if(button)button.textContent='Copy link';toast('Share link copied')}catch(error){toast(error?.message||'Clip could not be shared');if(button)button.textContent='Share clip'}finally{if(button)button.disabled=false}}
async function unshareClip(clip){if(!clip)return;const existing=sharedClipUrl(clip);if(!existing)return;const button=document.getElementById('detailUnshare');if(button?.disabled)return;if(!confirm('Stop sharing this clip? The public link will no longer work and the uploaded video will be removed.'))return;if(button){button.disabled=true;button.textContent='Removing...'}try{const auth=reply(await nativeGetClipShareAuthorization());if(auth.success===false)throw new Error(auth.error);const shareId=new URL(existing).pathname.split('/').filter(Boolean).pop();if(!shareId)throw new Error('Invalid share link');const response=await fetch(`${auth.server}/api/clips/${encodeURIComponent(shareId)}`,{method:'DELETE',headers:{Authorization:`Bearer ${auth.token}`,'Content-Type':'application/json'}});const result=await response.json().catch(()=>({}));if(!response.ok)throw new Error(result.error||'The shared clip could not be removed');rememberClipShareUrl(clip,'');if(activeDetailsClip)openClipDetails(clip);else openDetail(clip);toast('Clip sharing stopped')}catch(error){toast(error?.message||'The shared clip could not be removed');if(button)button.textContent='Stop sharing'}finally{if(button)button.disabled=false}}
async function importClips(){try{const raw=await nativePickClips({mode:'files'}),paths=Array.isArray(raw)?raw:JSON.parse(raw||'[]');if(!paths.length)return;let imported=0;const failures=[];const destination=activeFolder.startsWith('__')?'':activeFolder;for(const path of paths){const result=reply(await nativeImportClip({path,destFolder:destination}));if(result.success===false)failures.push(result.error||path);else imported++}await refresh();toast(failures.length?`${imported} imported · ${failures.length} failed`: `${imported} clip${imported===1?'':'s'} imported`)}catch(error){toast(error?.message||'Clip import failed')}}
function createClipFolder(parent=''){pendingFolderParent=parent;const modal=document.getElementById('folderModal'),input=document.getElementById('folderName');document.getElementById('folderModalTitle').textContent=parent?`Create a folder in ${parent}`:'Create a folder';document.getElementById('folderModalDescription').textContent=parent?`Add a subfolder inside ${parent}.`:'Keep replays and imported videos easy to find.';input.value='';modal.classList.add('open');input.focus()}
function closeFolderModal(){document.getElementById('folderModal').classList.remove('open')}
async function submitClipFolder(){const input=document.getElementById('folderName'),name=input.value.trim(),button=document.getElementById('createFolderSubmit');if(!name){input.focus();return toast('Enter a folder name')}button.disabled=true;try{const result=reply(await nativeCreateClipFolder({name,parentFolder:pendingFolderParent}));if(result.success===false)throw new Error(result.error||'Folder could not be created');closeFolderModal();await refresh();activeFolder=result.folder||[pendingFolderParent,name].filter(Boolean).join('/');renderFolders();render();toast('Folder created')}catch(error){toast(error?.message||'Folder could not be created')}finally{button.disabled=false}}
async function deleteClipFolder(folder){
 const clips=allClips().filter(clip=>clip.folder===folder||clip.folder.startsWith(`${folder}/`));
 if(!confirm(`Move "${folder}" and its ${clips.length} clip${clips.length===1?'':'s'} to the Windows Recycle Bin?`))return;
 if(typeof window.nativeDeleteClipFolder!=='function')return toast('Deleting folders requires the Y4hrware Clips app.');
 try{
  const result=reply(await window.nativeDeleteClipFolder({folder}));
  if(result.success===false)throw new Error(result.error||'Folder could not be deleted.');
  for(const clip of clips){
   favoriteClipPaths.delete(String(clip.filename));
   delete clipShareLinks[String(clip.filename)];
   bulkSelectedClipPaths.delete(String(clip.filename))
  }
  localStorage.setItem('y4h-favorite-clips',JSON.stringify([...favoriteClipPaths]));
  localStorage.setItem('y4h-clip-share-links',JSON.stringify(clipShareLinks));
  if(activeFolder===folder||activeFolder.startsWith(`${folder}/`))activeFolder=folderParent(folder);
  selectedFolder='';
  await refresh();
  toast('Folder moved to the Windows Recycle Bin')
 }catch(error){toast(error?.message||'Folder could not be deleted.')}
}
function openRecorder(){document.getElementById('recModal').classList.add('open')}function closeRecorder(){document.getElementById('recModal').classList.remove('open')}
function loadRecorder(){try{const s=JSON.parse(localStorage.getItem('y4h-recorder')||'{}');if(s.seconds)seconds.value=s.seconds;if(s.fps)fps.value=s.fps;if(s.height!==undefined)height.value=s.height;if(s.hotkey){hotkey.dataset.vk=s.hotkey;hotkey.textContent=s.label||'F10'}}catch{}}
function saveRecorder(){saveClipSettings()}
function formatRecorderDuration(ms){const total=Math.max(0,Math.floor((Number(ms)||0)/1000));return `${String(Math.floor(total/60)).padStart(2,'0')}:${String(total%60).padStart(2,'0')}`}
function cancelRecorderRecovery(){if(recoveryTimer){clearTimeout(recoveryTimer);recoveryTimer=null}recoveryAttempts=0}
function shouldRecoverRecorder(error){return recorderWanted&&!replaySaving&&!/2\s*gb|disk space|free space|less than 1\s*gb|insufficient storage|storage limit/i.test(error)}
async function reportRecorderBufferRecovery(result){if(!result?.recoveryFound)return;await refresh();toast(result.recoveryIndexed?'An interrupted replay was preserved in the Recovery folder and has an MP4 index.':'An interrupted replay was preserved in the Recovery folder, but its MP4 may be incomplete.')}
function scheduleRecorderRecovery(){if(!recorderWanted||replaySaving||recoveryTimer||recoveryInProgress)return;if(recoveryAttempts>=5){recorderWanted=false;toast('Automatic recorder recovery failed. Turn recording on to try again.');return}const delays=[350,800,1600,3200,6400];recoveryTimer=setTimeout(async()=>{recoveryTimer=null;if(!recorderWanted||replaySaving)return;recoveryInProgress=true;let retry=false;try{const result=reply(await nativeStartClipRecording(recorderPayload()));await reportRecorderBufferRecovery(result);if(result.success===false)throw new Error(result.error||'Recorder could not restart');cancelRecorderRecovery();recorderWasRecording=true;toast('Recorder restarted')}catch(error){lastRecorderErrorShown=error?.message||String(error);retry=true}finally{recoveryInProgress=false}await status();if(retry)scheduleRecorderRecovery()},delays[recoveryAttempts])}
async function status(){
 if(typeof window.nativeClipRecordingStatus!=='function'){
  document.getElementById('recCard').classList.remove('on','error','saving');
  document.getElementById('recStatus').textContent='Open the desktop app';
  updateClipDashboard({recording:false});
  return {recording:false}
 }
 try{
  const s=reply(await nativeClipRecordingStatus()),recording=!!s.recording,error=String(s.error||'');
  const autoClipEvents=Number(s.autoClipEvents)||0,autoClipError=String(s.autoClipError||'');
  if(autoClipEvents>lastAutoClipEventCount){
   lastAutoClipEventCount=autoClipEvents;
   if(clipSettings.autoClipOnKill&&recording&&!replaySaving){toast('Blox Fruits kill detected · saving replay');saveReplayNow()}
  }else if(autoClipEvents<lastAutoClipEventCount)lastAutoClipEventCount=autoClipEvents;
  if(clipSettings.autoClipOnKill&&autoClipError&&autoClipError!==lastAutoClipErrorShown){lastAutoClipErrorShown=autoClipError;toast(autoClipError)}
  if(!autoClipError)lastAutoClipErrorShown='';
  updateClipDashboard(s);
  const card=document.getElementById('recCard');
  card.classList.toggle('on',recording);
  card.classList.toggle('error',!recording&&!!error);
  card.classList.toggle('saving',replaySaving);
  const statusText=document.getElementById('recStatus'),errorDetail=document.getElementById('recErrorDetail');
  statusText.title=error||lastReplaySaveError||'';
  const replayEstimate=Number(s.bitrate)>0
   ?` · ~${bytes(Number(s.bitrate)*(Number(document.getElementById('seconds').value)||30)/8)} replay`
   :'';
  const freeSpace=s.diskSpaceAvailable?` · ${bytes(s.availableDiskBytes)} free`:' · free space unavailable';
  statusText.textContent=replaySaving?'Saving replay…':error?'Recorder stopped · see details':lastReplaySaveError?'Replay save failed · see details':recording
   ?`Recording · ${formatRecorderDuration(s.elapsedMs)} · ${s.fps||fps.value} FPS · ${bytes(s.bufferBytes||0)}${replayEstimate}${freeSpace}`
   :'Off';
  if(errorDetail){const visibleError=error||lastReplaySaveError;errorDetail.textContent=visibleError;errorDetail.hidden=!visibleError;errorDetail.style.display=visibleError?'block':'none'}
  if(error&&error!==lastRecorderErrorShown){lastRecorderErrorShown=error;toast(error)}
  if(!error)lastRecorderErrorShown='';
  document.getElementById('toggleRec').textContent=recording?'Turn off recorder':'Turn on recorder';
  const action=document.getElementById('saveReplayAction');
  if(action){
   action.disabled=replaySaving||!recording;
   action.textContent=replaySaving?`Saving ${Math.max(0,Math.min(99,Number(window._replayProgress||0)))}%`:recording?`Save replay · ${document.getElementById('hotkey').textContent}`:'Save replay';
   action.title=recording?'Save the last moments now':error||'Turn on the replay recorder first'
  }
  if(recording){recorderWasRecording=true;cancelRecorderRecovery()}
  else if(recorderWasRecording&&!replaySaving&&recorderWanted&&!error){scheduleRecorderRecovery()}
  else if(!recording&&shouldRecoverRecorder(error)){scheduleRecorderRecovery()}
  if(!recording)recorderWasRecording=false;
  return s
 }catch(error){
  const card=document.getElementById('recCard');
  card.classList.remove('on');
  card.classList.add('error');
  document.getElementById('recStatus').textContent='Recorder status unavailable';
  document.getElementById('recStatus').title=error?.message||String(error);
  updateClipDashboard({recording:false});
  if(shouldRecoverRecorder(error?.message||String(error)))scheduleRecorderRecovery();
  return {recording:false,error:error?.message||String(error)}
 }
}
function recorderPayload(){const secondsEl=document.getElementById('seconds'),fpsEl=document.getElementById('fps'),heightEl=document.getElementById('height'),hotkeyEl=document.getElementById('hotkey');return {seconds:+secondsEl.value,fps:+fpsEl.value,height:+heightEl.value,hotkey:+hotkeyEl.dataset.vk,includeCursor:clipSettings.includeCursor,audioCapture:clipSettings.audioCapture,enhancement:clipSettings.enhancement,captureMode:clipSettings.captureMode,game:'auto',autoClipOnKill:clipSettings.autoClipOnKill,compatibilityMode:clipSettings.compatibilityMode,debugFrameDump:clipSettings.debugFrameDump}}
async function startRecorder(){recorderWanted=true;const current=reply(await nativeClipRecordingStatus());if(current.recording){recorderWasRecording=true;return true}const result=reply(await nativeStartClipRecording(recorderPayload()));await reportRecorderBufferRecovery(result);if(result.success===false){const message=result.error||'Recorder could not start';lastRecorderErrorShown=message;toast(message);await status();return false}cancelRecorderRecovery();recorderWasRecording=true;await status();return true}
async function finishReplaySave(action){
 try{
  let result;
  do{
   await shareWait(50);
   result=reply(await nativeReplaySaveStatus());
   if(result.success===false)throw new Error(result.error||'Replay status could not be read');
   window._replayProgress=result.progress||0;
   if(action)action.textContent=`Saving ${Math.max(0,Math.min(99,Number(result.progress||0)))}% · ${result.stage||'Working'}`
  }while(!result.finished);
  if(result.failed)throw new Error(result.error||'Replay could not be saved');
  lastReplaySaveError='';
  toast('Replay saved to your library');
  await refresh();
  if(typeof window.nativeShowReplaySaved==='function'){
   const shown=reply(await nativeShowReplaySaved());
   if(shown.success===false)toast('Replay saved. The confirmation overlay could not be shown.')
  }
 }catch(error){
  lastReplaySaveError=error?.message||'Replay could not be saved';
  toast(lastReplaySaveError,9000,true)
 }finally{
  replaySaving=false;
  window._replayProgress=0;
  await status()
 }
}
async function saveReplayNow(){
 if(replaySaving)return;
 replaySaving=true;
 window._replayProgress=0;
 const action=document.getElementById('saveReplayAction');
 if(action)action.disabled=true;
 try{
  const started=reply(await nativeSaveReplayClip());
  if(started.success===false)throw new Error(started.error||'Replay could not be saved');
  toast('Replay is being saved in the background');
  void finishReplaySave(action)
 }catch(error){
  replaySaving=false;
  window._replayProgress=0;
  lastReplaySaveError=error?.message||'Replay could not be saved';
  toast(lastReplaySaveError,9000,true);
  await status()
 }
}
async function triggerReplayClipFromNative(){await saveReplayNow()}
async function toggleRecorder(){const button=document.getElementById('toggleRec');button.disabled=true;try{const s=await status();if(s.recording){recorderWanted=false;recorderWasRecording=false;cancelRecorderRecovery();const stopped=reply(await nativeStopClipRecording());if(stopped.error)toast(stopped.error)}else{const saved=await saveClipSettings();if(saved?.success===false)throw new Error(saved.error||'Recorder settings could not be saved');await startRecorder()}}catch(error){toast(error?.message||'Recorder could not be updated')}finally{button.disabled=false;await status()}}
function listenForClipHotkey(button,commit){button.textContent='Press a key';button.blur();const listener=e=>{e.preventDefault();e.stopImmediatePropagation();const pressed=String(e.key||e.code||'').toUpperCase();const functionKey=pressed.match(/^F([1-9]|1[0-2])$/);const label=functionKey?`F${functionKey[1]}`:/^[A-Z0-9]$/.test(pressed)?pressed:'';if(!label)return;button.textContent=label;button.dataset.vk=label.startsWith('F')?111+Number(label.slice(1)):label.charCodeAt(0);window.removeEventListener('keydown',listener,true);commit()};window.addEventListener('keydown',listener,true)}
function captureHotkey(){listenForClipHotkey(document.getElementById('hotkey'),saveRecorder)}
function ensureAdvancedSettings(){
 const layout=document.querySelector('.settings-layout'),storage=layout?.querySelector('.settings-card.wide');
 if(!layout||document.getElementById('captureMode'))return;
 const recording=layout.querySelector('.settings-card');
 recording?.insertAdjacentHTML('beforeend','<div class="setting-row"><div class="setting-copy"><b>Start recorder with the app</b><span>Replay recording starts automatically</span></div><button id="autoRecord" class="switch" onclick="toggleClipSetting(\'autoRecord\')"></button></div>');
 const card=document.createElement('article');
 card.className='settings-card';
 card.innerHTML='<h3>Capture</h3><p>Choose what appears in saved clips.</p><div class="setting-row"><div class="setting-copy"><b>Show mouse cursor</b><span>Include the pointer in the video</span></div><button id="includeCursor" class="switch on" onclick="toggleClipSetting(\'includeCursor\')"></button></div><div class="setting-row"><div class="setting-copy"><b>Audio capture</b><span>Capture PC sound, optionally mixed with the microphone</span></div><select id="audioCapture" onchange="saveClipSettings()"><option value="system">PC sound only</option><option value="system-microphone">PC sound + microphone</option></select></div><div class="setting-row"><div class="setting-copy"><b>Automatic enhancement</b><span>GPU filter applied before encoding</span></div><select id="enhancement" onchange="saveClipSettings()"><option value="off">Off</option><option value="auto">Automatic</option><option value="clarity">Clarity</option><option value="vibrant">Vibrant</option><option value="bright">Bright</option></select></div><div class="setting-row"><div class="setting-copy"><b>Capture mode</b><span>Capture the display or detect the active game window</span></div><select id="captureMode" onchange="saveClipSettings()"><option value="screen">Full screen</option><option value="game">Automatic game detection</option></select></div><div class="setting-row"><div class="setting-copy"><b>Auto-save on kill</b><span>Detect English kill messages with Windows OCR</span></div><button id="autoClipOnKill" class="switch" onclick="toggleClipSetting(\'autoClipOnKill\')"></button></div><div class="setting-row"><div class="setting-copy"><b>Force compatibility mode</b><span>Use the CPU encoder; enabled automatically on AMD GPUs</span></div><button id="compatibilityMode" class="switch" onclick="toggleClipSetting(\'compatibilityMode\')"></button></div><div class="setting-row"><div class="setting-copy"><b>Debug frame dumps</b><span>Save the first captured and decoded frame as PNG files</span></div><button id="debugFrameDump" class="switch" onclick="toggleClipSetting(\'debugFrameDump\')"></button></div>';
 layout.insertBefore(card,storage||null)
}
async function loadClipSettings(){if(typeof nativeLoadClipSettings==='function'){const saved=reply(await nativeLoadClipSettings());clipSettings={...clipSettings,...saved};seconds.value=String(saved.seconds||30);fps.value=String(saved.fps||60);height.value=String(saved.height??1080);hotkey.dataset.vk=String(saved.hotkey||121);hotkey.textContent=saved.hotkeyLabel||'F10'}else{try{clipSettings={...clipSettings,...JSON.parse(localStorage.getItem('y4h-clip-settings')||'{}')}}catch{}}['hoverPreview','compactGrid','autoRecord','autoClipOnKill','includeCursor','compatibilityMode','debugFrameDump'].forEach(name=>document.getElementById(name)?.classList.toggle('on',!!clipSettings[name]));document.getElementById('sortOrder').value=clipSettings.sortOrder;document.getElementById('enhancement').value=clipSettings.enhancement;document.getElementById('captureMode').value=clipSettings.captureMode;document.getElementById('audioCapture').value=clipSettings.audioCapture||'system';clipSettings.targetGame='auto';syncSettingsControls();syncAllStyledSelects()}
async function saveClipSettings(){clipSettings.sortOrder=document.getElementById('sortOrder').value;clipSettings.enhancement=document.getElementById('enhancement').value;clipSettings.captureMode=document.getElementById('captureMode').value;clipSettings.audioCapture=document.getElementById('audioCapture').value;clipSettings.targetGame='auto';const payload={...clipSettings,seconds:+seconds.value,fps:+fps.value,height:+height.value,hotkey:+hotkey.dataset.vk,hotkeyLabel:hotkey.textContent};if(typeof nativeSaveClipSettings==='function')return reply(await nativeSaveClipSettings(payload));localStorage.setItem('y4h-clip-settings',JSON.stringify(payload));return {success:true}}
async function toggleClipSetting(name){clipSettings[name]=!clipSettings[name];document.getElementById(name).classList.toggle('on',clipSettings[name]);const saved=await saveClipSettings();if(saved?.success===false){clipSettings[name]=!clipSettings[name];document.getElementById(name).classList.toggle('on',clipSettings[name]);return toast(saved.error||'Setting could not be saved')}if(['autoRecord','autoClipOnKill'].includes(name)&&clipSettings[name])await startRecorder();render()}
function openSettings(){closeDetail();document.getElementById('workspace').classList.add('settings-open');document.getElementById('settingsPage').classList.add('open');document.getElementById('settingsNav').classList.add('active');document.querySelectorAll('#folders .folder').forEach(el=>el.classList.remove('active'));syncSettingsControls();updateStorage();syncMobileNav()}
function closeSettings(){document.getElementById('workspace').classList.remove('settings-open');document.getElementById('settingsPage').classList.remove('open');document.getElementById('settingsNav').classList.remove('active');syncMobileNav()}
function syncSettingsControls(){document.getElementById('settingsSeconds').value=document.getElementById('seconds').value;document.getElementById('settingsFps').value=document.getElementById('fps').value;document.getElementById('settingsHeight').value=document.getElementById('height').value;const key=document.getElementById('settingsHotkey');key.textContent=document.getElementById('hotkey').textContent;key.dataset.vk=document.getElementById('hotkey').dataset.vk;syncAllStyledSelects()}
function commitSettingsControls(){document.getElementById('seconds').value=document.getElementById('settingsSeconds').value;document.getElementById('fps').value=document.getElementById('settingsFps').value;document.getElementById('height').value=document.getElementById('settingsHeight').value;const modalKey=document.getElementById('hotkey'),settingsKey=document.getElementById('settingsHotkey');modalKey.textContent=settingsKey.textContent;modalKey.dataset.vk=settingsKey.dataset.vk;saveRecorder()}
['settingsSeconds','settingsFps','settingsHeight'].forEach(id=>document.getElementById(id).addEventListener('change',commitSettingsControls));
function captureSettingsHotkey(){listenForClipHotkey(document.getElementById('settingsHotkey'),commitSettingsControls)}
async function updateStorage(){const usedLabel=document.getElementById('storageUsed'),totalLabel=document.getElementById('storageTotal');if(typeof nativeGetClipStorageStatus!=='function'){if(usedLabel)usedLabel.textContent=`${bytes(allClips().reduce((sum,clip)=>sum+Math.max(0,Number(clip.size)||0),0))} used by clips`;if(totalLabel)totalLabel.textContent='Drive details available in the desktop app';syncDashboardStorage();return}try{const data=reply(await nativeGetClipStorageStatus());if(data.success===false)throw new Error(data.error||'Storage information is unavailable.');const total=Number(data.capacity||0),used=allClips().reduce((sum,clip)=>sum+Math.max(0,Number(clip.size)||0),0);if(usedLabel)usedLabel.textContent=`${bytes(used)} used by clips`;if(totalLabel)totalLabel.textContent=total?`${bytes(data.free||0)} free of ${bytes(total)}`:'Drive information unavailable';document.getElementById('storageFill').style.width=total?`${Math.max(0,Math.min(100,used/total*100))}%`:'0%'}catch(error){if(usedLabel)usedLabel.textContent=`${bytes(allClips().reduce((sum,clip)=>sum+Math.max(0,Number(clip.size)||0),0))} used by clips`;if(totalLabel)totalLabel.textContent=error?.message||'Drive details unavailable'}syncDashboardStorage()}
function syncDashboardStorage(){const used=document.getElementById('storageUsed'),details=document.getElementById('storageTotal'),storage=document.getElementById('dashboardStorage'),description=document.getElementById('dashboardStorageDetail');if(storage&&used)storage.textContent=used.textContent.replace(' used by clips','');if(description&&details)description.textContent=details.textContent}
function colorWithAlpha(hex,alpha){const value=String(hex||'#121212').replace('#','');if(!/^[0-9a-f]{6}$/i.test(value))return `rgba(18,18,18,${alpha})`;return `rgba(${parseInt(value.slice(0,2),16)},${parseInt(value.slice(2,4),16)},${parseInt(value.slice(4,6),16)},${alpha})`}
async function applyMainTheme(){if(typeof nativeLoadSettings!=='function')return;const raw=await nativeLoadSettings(),settings=reply(raw),root=document.documentElement,surface=settings.uiSurfaceColor||'#121212',opacity=Math.max(0,Math.min(1,Number(settings.uiSurfaceOpacity??55)/100));root.style.setProperty('--accent',settings.uiAccentColor||'#7c5cf0');root.style.setProperty('--bg',settings.uiBackgroundColor||'#0a1224');root.style.setProperty('--panel',surface);root.style.setProperty('--panel-glass',colorWithAlpha(surface,opacity));root.style.setProperty('--panel-strong',colorWithAlpha(surface,Math.min(1,opacity+.18)));root.style.setProperty('--text',settings.uiTextColor||'#eef1fa');root.style.setProperty('--radius',`${Number(settings.uiCornerRadius||10)}px`);root.style.setProperty('--blur',`${Number(settings.uiBlurStrength||6)}px`);document.body.classList.toggle('reduce-motion',!!settings.reduceMotion);if(settings.backgroundImage){const background=url(settings.backgroundImage).replace(/"/g,'%22');root.style.setProperty('--app-wallpaper',`url("${background}")`)}else root.style.removeProperty('--app-wallpaper')}
const wait=ms=>new Promise(resolve=>setTimeout(resolve,ms));
function installClipDateFilter(){const toolbar=document.querySelector('.toolbar');if(!toolbar||document.getElementById('toolbarDateFilter'))return;const select=document.createElement('select');select.id='toolbarDateFilter';select.className='sort-control';select.setAttribute('aria-label','Filter clips by date');select.innerHTML='<option value="all">Any date</option><option value="day">Last 24 hours</option><option value="week">Last 7 days</option><option value="month">Last 30 days</option>';select.addEventListener('change',render);document.getElementById('toolbarSort')?.after(select)}
async function autoStartRecorder(){if(!clipSettings.autoRecord&&!clipSettings.autoClipOnKill){recorderWanted=false;return status()}recorderWanted=true;let lastError='';for(let attempt=0;attempt<8;attempt++){try{if(typeof nativeStartClipRecording!=='function'||typeof nativeClipRecordingStatus!=='function')throw new Error('Recorder is still loading');const current=reply(await nativeClipRecordingStatus());if(current.recording){recorderWasRecording=true;await status();return true}const result=reply(await nativeStartClipRecording(recorderPayload()));if(result.success!==false){recorderWasRecording=true;cancelRecorderRecovery();await status();return true}lastError=result.error||'Recorder could not start'}catch(error){lastError=error?.message||String(error)}await wait(500)}document.getElementById('recStatus').textContent='Could not start';toast(`Automatic recording failed: ${lastError}`);scheduleRecorderRecovery();return false}
function enhanceClipShell(){const library=document.getElementById('library'),grid=document.getElementById('grid'),toolbar=document.querySelector('.toolbar');if(library&&grid&&!document.getElementById('libraryWelcome')){const welcome=document.createElement('div');welcome.id='libraryWelcome';welcome.className='library-welcome';welcome.innerHTML='<div class="welcome-copy"><span class="welcome-kicker">YOUR HIGHLIGHT REEL</span><strong>Every great moment, in one place.</strong><span>Replay, organize and share your favorite captures.</span></div><div class="welcome-total"><b id="libraryTotal">0</b><span>saved clips</span></div>';library.insertBefore(welcome,grid)}if(toolbar&&!document.getElementById('toolbarSort')){const select=document.createElement('select');select.id='toolbarSort';select.className='sort-control';select.setAttribute('aria-label','Sort clips');select.innerHTML='<option value="newest">Newest first</option><option value="oldest">Oldest first</option><option value="name">Name A–Z</option>';select.value=clipSettings.sortOrder;select.addEventListener('change',()=>{document.getElementById('sortOrder').value=select.value;saveClipSettings();render()});const search=toolbar.querySelector('.search');search?.after(select)}if(toolbar&&!document.getElementById('saveReplayAction')){const action=document.createElement('button');action.id='saveReplayAction';action.className='btn replay-action';action.type='button';action.textContent='Start replay';action.onclick=saveReplayNow;const firstAction=toolbar.querySelector('button');toolbar.insertBefore(action,firstAction)}if(toolbar&&!document.getElementById('toolbarActions')){const actions=document.createElement('div');actions.id='toolbarActions';actions.className='toolbar-actions';toolbar.querySelectorAll(':scope > button').forEach(button=>actions.append(button));toolbar.append(actions)}const recorderState=document.querySelector('.recorder-state>div');if(recorderState&&!document.getElementById('recErrorDetail')){const detail=document.createElement('small');detail.id='recErrorDetail';detail.className='rec-error-detail';detail.hidden=true;recorderState.append(detail)}document.querySelector('.storage-meta span:last-child')?.setAttribute('id','storageTotal');document.getElementById('sortOrder')?.addEventListener('change',event=>{const select=document.getElementById('toolbarSort');if(select)select.value=event.currentTarget.value})}
function clearClipSearch(){const search=document.getElementById('search');search.value='';render();search.focus()}
function clearClipFilters(){document.getElementById('search').value='';const dateFilter=document.getElementById('toolbarDateFilter');if(dateFilter){dateFilter.value='all';syncStyledSelect(dateFilter)}render();document.getElementById('search').focus()}
document.getElementById('folderName').addEventListener('keydown',event=>{if(event.key==='Enter')submitClipFolder()});
document.addEventListener('keydown',event=>{if(event.key==='Escape'){if(document.getElementById('folderModal').classList.contains('open'))closeFolderModal();else if(document.getElementById('clipDetailsModal').classList.contains('open'))closeClipDetails();else if(document.getElementById('detail').classList.contains('open'))closeDetail();else if(document.getElementById('recModal').classList.contains('open'))closeRecorder();else if(document.getElementById('search')===document.activeElement)clearClipSearch()}if((event.ctrlKey||event.metaKey)&&event.key.toLowerCase()==='f'){event.preventDefault();document.getElementById('search').focus()}});
const bulkSelectedClipPaths=new Set();
let bulkActionsBusy=false;
function updateClipBulkActions(){
  const panel=document.getElementById('bulkClipActions');
  if(!panel)return;
  const count=bulkSelectedClipPaths.size;
  panel.hidden=count===0;
  document.getElementById('bulkClipCount').textContent=`${count} selected`;
  const selected=allClips().filter(clip=>bulkSelectedClipPaths.has(String(clip.filename)));
  const destinations=groups.filter(group=>selected.some(clip=>clip.folder!==group.folder));
  const destination=document.getElementById('bulkClipDestination');
  destination.innerHTML='<option value="">Move selected to…</option>'+destinations.map(group=>`<option value="${esc(group.folder)}">${esc(folderLabel(group.folder))}</option>`).join('');
  const visibleSelections=[...document.querySelectorAll('#grid .clip-select')];
  const selectVisible=document.getElementById('bulkClipSelectVisible');
  selectVisible.textContent=visibleSelections.length&&visibleSelections.every(checkbox=>checkbox.checked)
    ?'Deselect visible':'Select visible';
  for(const id of ['bulkClipSelectVisible','bulkClipMove','bulkClipTrash','bulkClipClear'])document.getElementById(id).disabled=bulkActionsBusy||count===0;
  document.getElementById('bulkClipMove').disabled=bulkActionsBusy||count===0||destinations.length===0;
  destination.disabled=bulkActionsBusy||destinations.length===0;
}
function installClipBulkActions(){
  const toolbar=document.querySelector('.toolbar'),grid=document.getElementById('grid');
  if(!toolbar||!grid)return;
  const panel=document.createElement('div');
  panel.id='bulkClipActions';
  panel.className='bulk-clip-actions';
  panel.setAttribute('role','toolbar');
  panel.setAttribute('aria-label','Selected clip actions');
  panel.hidden=true;
  panel.innerHTML='<span id="bulkClipCount" aria-live="polite">0 clips selected</span><button id="bulkClipSelectVisible" class="btn" type="button">Select visible</button><label class="bulk-clip-destination"><span class="sr-only">Destination folder</span><select id="bulkClipDestination" aria-label="Destination folder"><option value="">Move selected to…</option></select></label><button id="bulkClipMove" class="btn" type="button">Move</button><button id="bulkClipTrash" class="btn danger" type="button">Move to trash</button><button id="bulkClipClear" class="btn bulk-clip-clear" type="button">Clear selection</button>';
  toolbar.append(panel);
  const clipForCard=card=>{
    const source=card.querySelector('video')?.getAttribute('src')||'';
    return allClips().find(clip=>url(clip.filename)===source);
  };
  const syncCards=()=>{
    for(const card of grid.querySelectorAll('.clip')){
      const clip=clipForCard(card);
      if(!clip)continue;
      let checkbox=card.querySelector('.clip-select');
      if(!checkbox){
        checkbox=document.createElement('input');
        checkbox.type='checkbox';
        checkbox.className='clip-select';
        checkbox.setAttribute('aria-label',`Select ${cleanName(clip.name)}`);
        checkbox.addEventListener('click',event=>event.stopPropagation());
        checkbox.addEventListener('change',()=>{
          if(checkbox.checked)bulkSelectedClipPaths.add(String(clip.filename));
          else bulkSelectedClipPaths.delete(String(clip.filename));
          card.classList.toggle('is-selected',checkbox.checked);
          updateClipBulkActions();
        });
        card.querySelector('.preview')?.append(checkbox);
      }
      checkbox.checked=bulkSelectedClipPaths.has(String(clip.filename));
      card.classList.toggle('is-selected',checkbox.checked);
    }
    updateClipBulkActions();
  };
  const observer=new MutationObserver(syncCards);
  observer.observe(grid,{childList:true,subtree:true});
  document.getElementById('bulkClipSelectVisible').addEventListener('click',()=>{
    const visible=Array.from(grid.querySelectorAll('.clip-select'));
    const shouldSelect=visible.some(checkbox=>!checkbox.checked);
    visible.forEach(checkbox=>{
      if(checkbox.checked!==shouldSelect){checkbox.checked=shouldSelect;checkbox.dispatchEvent(new Event('change',{bubbles:true}))}
    });
  });
  document.getElementById('bulkClipClear').addEventListener('click',()=>{
    bulkSelectedClipPaths.clear();
    grid.querySelectorAll('.clip-select').forEach(checkbox=>{checkbox.checked=false;checkbox.closest('.clip')?.classList.remove('is-selected')});
    updateClipBulkActions();
  });
  document.getElementById('bulkClipMove').addEventListener('click',async()=>{
    const destination=document.getElementById('bulkClipDestination').value;
    if(!destination)return toast('Choose a destination folder first.');
    if(typeof nativeMoveClip!=='function')return toast('Moving clips requires the Y4hrware Clips app.');
    const clips=allClips().filter(clip=>bulkSelectedClipPaths.has(String(clip.filename))&&clip.folder!==destination);
    if(!clips.length)return;
    bulkActionsBusy=true;updateClipBulkActions();
    let moved=0;const failures=[];
    for(const clip of clips){
      try{const result=reply(await nativeMoveClip({path:clip.filename,destFolder:destination}));if(result.success===false)throw new Error(result.error||'Move failed');bulkSelectedClipPaths.delete(String(clip.filename));moved++}
      catch(error){failures.push(error?.message||cleanName(clip.name))}
    }
    await refresh();
    bulkActionsBusy=false;updateClipBulkActions();
    toast(failures.length?`${moved} moved · ${failures.length} failed`:`${moved} clip${moved===1?'':'s'} moved`);
  });
  document.getElementById('bulkClipTrash').addEventListener('click',async()=>{
    const clips=allClips().filter(clip=>bulkSelectedClipPaths.has(String(clip.filename)));
    if(!clips.length||!confirm(`Move ${clips.length} selected clip${clips.length===1?'':'s'} to trash?`))return;
    if(typeof nativeDeleteClip!=='function')return toast('Deleting clips requires the Y4hrware Clips app.');
    bulkActionsBusy=true;updateClipBulkActions();
    let trashed=0;const failures=[];
    for(const clip of clips){
      try{const result=reply(await nativeDeleteClip({path:clip.filename}));if(result.success===false)throw new Error(result.error||'Delete failed');bulkSelectedClipPaths.delete(String(clip.filename));trashed++}
      catch(error){failures.push(error?.message||cleanName(clip.name))}
    }
    await refresh();
    bulkActionsBusy=false;updateClipBulkActions();
    toast(failures.length?`${trashed} moved to trash · ${failures.length} failed`:`${trashed} clip${trashed===1?'':'s'} moved to trash`);
  });
  syncCards();
}
async function sendClipUsageHeartbeat(){if(TEMPORARY_OFFLINE_MODE||LOCAL_NO_LICENSE_MODE||typeof window.nativeClipUsageHeartbeat!=='function')return;try{const result=reply(await window.nativeClipUsageHeartbeat());if(!result.success)console.warn('Clip usage heartbeat failed:',result.error||'Unknown error')}catch(error){console.warn('Clip usage heartbeat failed:',error?.message||error)}}

/* ---------- Library polish: day groups, layout toggle, breadcrumbs, command palette, mobile nav ---------- */
function folderLabel(name){return name==='.'?'Library root':name}
function backSvg(){return '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m15 6-6 6 6 6"/></svg>'}
function dayKey(ms){return Number(ms)?new Date(Number(ms)).toDateString():'unknown'}
function dayLabel(ms){
 if(!Number(ms))return 'Date unavailable';
 const date=new Date(Number(ms)),today=new Date(),yesterday=new Date(Date.now()-864e5);
 if(date.toDateString()===today.toDateString())return 'Today';
 if(date.toDateString()===yesterday.toDateString())return 'Yesterday';
 return new Intl.DateTimeFormat(undefined,{weekday:'long',day:'numeric',month:'long',year:date.getFullYear()!==today.getFullYear()?'numeric':undefined}).format(date)
}
function dayHead(label,count){const head=document.createElement('h3');head.className='day-head';head.innerHTML=`<b>${esc(label)}</b><span>${esc(count)}</span>`;return head}
function setViewMode(mode){viewMode=mode==='list'?'list':'grid';try{localStorage.setItem('y4h-view-mode',viewMode)}catch{}syncViewToggle();render()}
function syncViewToggle(){document.querySelectorAll('#viewToggle button').forEach(button=>{const on=button.dataset.view===viewMode;button.classList.toggle('active',on);button.setAttribute('aria-pressed',String(on))})}
function installViewToggle(){
 const toolbar=document.querySelector('.toolbar');
 if(!toolbar||document.getElementById('viewToggle'))return;
 const box=document.createElement('div');box.id='viewToggle';box.className='view-toggle';box.setAttribute('role','group');box.setAttribute('aria-label','Library layout');
 box.innerHTML='<button type="button" data-view="grid" aria-label="Grid view" title="Grid view"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" aria-hidden="true"><rect x="3" y="3" width="7" height="7" rx="1.5"/><rect x="14" y="3" width="7" height="7" rx="1.5"/><rect x="3" y="14" width="7" height="7" rx="1.5"/><rect x="14" y="14" width="7" height="7" rx="1.5"/></svg></button><button type="button" data-view="list" aria-label="List view" title="List view"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" aria-hidden="true"><path d="M4 6h16M4 12h16M4 18h16"/></svg></button>';
 box.querySelectorAll('button').forEach(button=>button.onclick=()=>setViewMode(button.dataset.view));
 toolbar.append(box);syncViewToggle();
 const actions=document.createElement('div');actions.className='toolbar-extra';
 actions.innerHTML='<button type="button" class="btn" data-act="recorder">Recorder</button><button type="button" class="btn primary" data-act="import">Import</button><button type="button" class="btn" data-act="folder">Open folder</button>';
 actions.querySelector('[data-act=recorder]').onclick=()=>openRecorder();actions.querySelector('[data-act=import]').onclick=()=>importClips();actions.querySelector('[data-act=folder]').onclick=()=>nativeOpenClipsFolder();
 toolbar.append(actions)
}
function detailBarHtml(clip){
 const parts=String(clip.folder||'').split('/').filter(Boolean);let path='';
 const where=activeFolder==='__favorites__'?'Favorites':activeFolder==='__home__'?'Home':activeFolder?folderLabel(activeFolder.split('/').pop()):'Clips';
 return `<div class="dbar"><button class="iback" type="button" onclick="closeDetail()" aria-label="Back to ${esc(where)}" title="Back (Esc)">${backSvg()}<span>${esc(where)}</span></button><nav class="crumbs" aria-label="Clip location"><button type="button" data-path="">Clips</button>${parts.map(part=>{path=path?`${path}/${part}`:part;return `<i>›</i><button type="button" data-path="${esc(path)}">${esc(folderLabel(part))}</button>`}).join('')}<i>›</i><span class="cur">${esc(cleanName(clip.name))}</span></nav></div>`
}
function goFolder(path){closeClipDetails();closeDetail();closeSettings();enterClipFolder(path)}
function leaveDetailTo(path){goFolder(path)}
function installCommandPalette(){
 if(document.getElementById('cmdPalette'))return;
 const wrap=document.createElement('div');wrap.id='cmdPalette';wrap.className='cmd-palette';wrap.hidden=true;
 wrap.innerHTML='<div class="cmd-box" role="dialog" aria-modal="true" aria-label="Command palette"><input id="cmdInput" type="text" placeholder="Search clips, folders and actions…" autocomplete="off" spellcheck="false" aria-label="Search clips, folders and actions"><ul id="cmdList" role="listbox"></ul><footer><span><kbd>↑</kbd><kbd>↓</kbd> navigate</span><span><kbd>↵</kbd> open</span><span><kbd>Esc</kbd> close</span></footer></div>';
 document.body.append(wrap);
 const input=wrap.querySelector('#cmdInput'),list=wrap.querySelector('#cmdList');let items=[],index=0;
 const folderPaths=()=>{const set=new Set();for(const group of groups){let path='';for(const part of String(group.folder||'').split('/').filter(Boolean)){path=path?`${path}/${part}`:part;set.add(path)}}return [...set].sort((a,b)=>a.localeCompare(b,undefined,{sensitivity:'base'}))};
 const paint=()=>list.querySelectorAll('li[data-i]').forEach(li=>{const on=Number(li.dataset.i)===index;li.classList.toggle('on',on);li.setAttribute('aria-selected',String(on));if(on)li.scrollIntoView({block:'nearest'})});
 const build=()=>{
  const q=input.value.trim().toLowerCase(),here=activeFolder&&!activeFolder.startsWith('__')?activeFolder:'';
  const actions=[
   {label:'Go to · Home',run:()=>goFolder('__home__')},
   {label:'Go to · All clips',run:()=>goFolder('')},
   {label:'Go to · Favorites',run:()=>goFolder('__favorites__')},
   {label:'New folder',hint:here||'Top level',run:()=>createClipFolder(here)},
   {label:'Import clips',run:()=>importClips()},
   {label:'Recorder settings',run:()=>openRecorder()},
   {label:'Open settings',run:()=>{closeDetail();openSettings()}},
   {label:viewMode==='list'?'Switch to grid view':'Switch to list view',run:()=>setViewMode(viewMode==='list'?'grid':'list')}
  ];
  const folderItems=folderPaths().map(path=>({label:`Go to · ${folderLabel(path)}`,run:()=>goFolder(path)}));
  const clipItems=allClips().sort((a,b)=>(b.modifiedAt||0)-(a.modifiedAt||0)).map(clip=>({label:cleanName(clip.name),hint:folderLabel(clip.folder)||'Clips',run:()=>{closeClipDetails();closeSettings();openDetail(clip)}}));
  const pool=q?[...actions,...folderItems,...clipItems]:[...actions,...clipItems.slice(0,5)];
  items=pool.filter(item=>!q||item.label.toLowerCase().includes(q)||String(item.hint||'').toLowerCase().includes(q)).slice(0,9);
  index=Math.min(index,Math.max(items.length-1,0));
  list.innerHTML=items.length?items.map((item,n)=>`<li role="option" data-i="${n}" aria-selected="${n===index}" class="${n===index?'on':''}"><span>${esc(item.label)}</span>${item.hint?`<small>${esc(item.hint)}</small>`:''}</li>`).join(''):'<li class="none">No results</li>'
 };
 const open=()=>{wrap.hidden=false;input.value='';index=0;build();input.focus()};
 const close=()=>{wrap.hidden=true};
 window.__openPalette=open;
 const run=n=>{const item=items[n];if(item){close();item.run()}};
 input.addEventListener('input',()=>{index=0;build()});
 list.addEventListener('click',event=>{const li=event.target.closest('li[data-i]');if(li)run(Number(li.dataset.i))});
 list.addEventListener('mousemove',event=>{const li=event.target.closest('li[data-i]');if(li&&Number(li.dataset.i)!==index){index=Number(li.dataset.i);paint()}});
 wrap.addEventListener('pointerdown',event=>{if(event.target===wrap)close()});
 wrap.addEventListener('keydown',event=>{
  event.stopPropagation();
  if(event.key==='Escape'){event.preventDefault();close()}
  else if(event.key==='ArrowDown'){event.preventDefault();index=Math.min(index+1,items.length-1);paint()}
  else if(event.key==='ArrowUp'){event.preventDefault();index=Math.max(index-1,0);paint()}
  else if(event.key==='Enter'){event.preventDefault();run(index)}
 });
 document.addEventListener('keydown',event=>{if((event.ctrlKey||event.metaKey)&&!event.shiftKey&&!event.altKey&&event.key.toLowerCase()==='k'){event.preventDefault();wrap.hidden?open():close()}},true);
 const search=document.querySelector('.toolbar .search');
 if(search&&!search.querySelector('.search-hint')){const hint=document.createElement('button');hint.type='button';hint.className='search-hint';hint.tabIndex=-1;hint.setAttribute('aria-label','Open command palette');hint.innerHTML='<kbd>Ctrl</kbd><kbd>K</kbd>';hint.onclick=event=>{event.preventDefault();open()};search.append(hint)}
}
function syncMobileNav(){
 const nav=document.getElementById('mobileNav');if(!nav)return;
 const settings=document.getElementById('settingsPage')?.classList.contains('open'),key=settings?'settings':activeFolder==='__favorites__'?'favorites':activeFolder==='__home__'?'home':'clips';
 nav.querySelectorAll('button').forEach(button=>{const on=button.dataset.nav===key;button.classList.toggle('active',on);if(on)button.setAttribute('aria-current','page');else button.removeAttribute('aria-current')})
}
function installMobileNav(){
 if(document.getElementById('mobileNav'))return;
 const nav=document.createElement('nav');nav.id='mobileNav';nav.className='mobile-nav';nav.setAttribute('aria-label','Main navigation');
 const svg=path=>`<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${path}</svg>`;
 nav.innerHTML=[['home','Home',svg('<path d="M3 11 12 3l9 8v9a1 1 0 0 1-1 1h-5v-6H9v6H4a1 1 0 0 1-1-1z"/>')],['clips','Clips',svg('<rect x="3" y="5" width="18" height="14" rx="2"/><path d="m10 9 5 3-5 3z"/>')],['favorites','Favorites',svg('<path d="m12 3.8 2.55 5.16 5.7.83-4.13 4.02.97 5.68L12 16.81l-5.09 2.68.97-5.68-4.13-4.02 5.7-.83z"/>')],['recorder','Recorder',svg('<circle cx="12" cy="12" r="8"/><circle cx="12" cy="12" r="3" fill="currentColor"/>')],['settings','Settings',svg('<circle cx="12" cy="12" r="3"/><path d="M12 3v3M12 18v3M3 12h3M18 12h3M5.6 5.6l2.1 2.1M16.3 16.3l2.1 2.1M18.4 5.6l-2.1 2.1M7.7 16.3l-2.1 2.1"/>')]].map(([key,label,icon])=>`<button type="button" data-nav="${key}">${icon}<span>${label}</span></button>`).join('');
 nav.querySelectorAll('button').forEach(button=>button.onclick=()=>{const key=button.dataset.nav;if(key==='home')goFolder('__home__');else if(key==='clips')goFolder('');else if(key==='favorites')goFolder('__favorites__');else if(key==='recorder')openRecorder();else{closeClipDetails();openSettings()}});
 document.body.append(nav);syncMobileNav()
}
function installHomePage(){
 const dash=document.getElementById('clipDashboard');
 if(!dash||dash.classList.contains('home-page'))return;
 dash.classList.add('home-page');
 const recorder=dash.querySelector('.dashboard-recorder'),metrics=dash.querySelector('.dashboard-metrics'),live=document.getElementById('dashboardLiveStatus'),actions=document.getElementById('dashboardActions');
 const header=dash.querySelector('.dashboard-heading'),recentHead=dash.querySelector('.recent-heading');
 const hero=document.createElement('div');hero.className='home-hero';
 hero.innerHTML='<div><div class="eyebrow" id="homeDate"></div><h1 id="homeGreeting"></h1><p id="homeSummary"></p></div><div class="home-hero-side"><button class="hsearch" id="homeSearch" type="button"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><circle cx="11" cy="11" r="7"/><path d="m20 20-4-4"/></svg><span>Search clips, folders, actions…</span><kbd>Ctrl</kbd><kbd>K</kbd></button></div>';
 if(live)hero.querySelector('.home-hero-side').prepend(live);
 const row=document.createElement('div');row.className='home-row';
 const feat=document.createElement('article');feat.className='feat';feat.id='homeFeatured';
 const col=document.createElement('div');col.className='home-col';
 const quick=document.createElement('section');quick.className='home-card';
 quick.innerHTML='<div class="ch"><b>Quick actions</b></div><div class="qgrid" id="homeQuickActions"></div>';
 if(recorder)col.append(recorder);col.append(quick);row.append(feat,col);
 const qa=quick.querySelector('#homeQuickActions');
 if(actions)actions.querySelectorAll('button').forEach(button=>{const label=button.textContent.trim();if(label==='Import'||label==='Open folder')qa.append(button)});
 const newFolder=document.createElement('button');newFolder.className='btn';newFolder.type='button';newFolder.textContent='New folder';newFolder.onclick=()=>createClipFolder('');qa.append(newFolder);
 const lower=document.createElement('div');lower.className='home-row2';
 lower.innerHTML='<section class="home-card"><div class="ch"><b>Activity</b><span class="mut">Last 7 days</span></div><div class="bars" id="homeBars"></div></section><section class="home-card"><div class="ch"><b>Folders</b><button class="lnk" type="button" data-go="">View all</button></div><div class="flist" id="homeFolders"></div></section>';
 const recent=document.createElement('section');recent.className='home-sec';recent.id='homeRecentSection';
 recent.innerHTML='<h3 class="day-head"><b>Recent clips</b><button class="lnk" type="button" data-go="">See all</button></h3><div class="grid home-grid" id="homeRecent"></div>';
 const favs=document.createElement('section');favs.className='home-sec';
 favs.innerHTML='<h3 class="day-head"><b>Favorites</b><span id="homeFavCount"></span><button class="lnk" type="button" data-go="__favorites__">See all</button></h3><div class="grid home-grid" id="homeFavs"></div>';
 if(metrics)metrics.insertAdjacentHTML('afterbegin','<article><span>CLIPS</span><b id="homeStatClips">0</b><small id="homeStatClipsDetail"></small></article><article><span>FAVORITES</span><b id="homeStatFavs">0</b><small>Pinned clips</small></article>');
 dash.replaceChildren(...[hero,row,metrics,lower,recent,favs].filter(Boolean));
 const legacy=document.createElement('div');legacy.hidden=true;[header,recentHead].filter(Boolean).forEach(node=>legacy.append(node));dash.append(legacy);
 dash.querySelectorAll('[data-go]').forEach(button=>button.onclick=()=>goFolder(button.dataset.go));
 document.getElementById('homeSearch').onclick=()=>window.__openPalette&&window.__openPalette();
}
function renderHome(){
 const dash=document.getElementById('clipDashboard');
 if(!dash||!dash.classList.contains('home-page'))return;
 const $=id=>document.getElementById(id);
 $('pageTitle').textContent='Home';
 const all=allClips(),sorted=all.slice().sort((a,b)=>(b.modifiedAt||0)-(a.modifiedAt||0)),favorites=all.filter(isFavorite);
 detailList=sorted.slice();
 const now=new Date(),hour=now.getHours(),greeting=hour<5?'Good night':hour<12?'Good morning':hour<18?'Good afternoon':'Good evening';
 const total=all.reduce((sum,clip)=>sum+(Number(clip.size)||0),0),weekAgo=Date.now()-7*864e5,week=all.filter(clip=>(clip.modifiedAt||0)>=weekAgo).length;
 $('homeDate').textContent=new Intl.DateTimeFormat(undefined,{weekday:'long',day:'numeric',month:'long'}).format(now);
 $('homeGreeting').textContent=greeting;
 $('homeSummary').textContent=libraryState==='loading'?'Loading your library…':`${all.length} ${all.length===1?'clip':'clips'} · ${bytes(total)} used · ${week} this week`;
 $('homeStatClips').textContent=String(all.length);
 $('homeStatClipsDetail').textContent=`${week} this week`;
 $('homeStatFavs').textContent=String(favorites.length);
 const feat=$('homeFeatured'),latest=sorted[0];
 if(latest){
  const media=latest.thumbnail?`<img src="${esc(latest.thumbnail)}" alt="" decoding="async">`:`<video muted preload="metadata" src="${url(latest.filename)}#t=0.5"></video>`;
  feat.innerHTML=`<div class="fprev">${media}<span class="badge">Latest clip</span><span class="fpg"><svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><path d="M8 5v14l11-7z"/></svg></span></div><div class="fbody"><div><b>${esc(cleanName(latest.name))}</b><small>${esc(clipDate(latest.modifiedAt))} · ${bytes(latest.size)} · ${esc(folderLabel(latest.folder)||'Library')}</small></div><span class="btn primary">Watch</span></div>`;
  feat.tabIndex=0;feat.setAttribute('role','button');feat.setAttribute('aria-label',`Play ${cleanName(latest.name)}`);
  feat.onclick=()=>openDetail(latest);feat.onkeydown=event=>{if(event.key==='Enter'||event.key===' '){event.preventDefault();openDetail(latest)}}
 }else{
  feat.removeAttribute('role');feat.onclick=null;
  feat.innerHTML=`<div class="feat-empty"><b>${libraryState==='loading'?'Loading your clips…':'Your next great moment starts here'}</b><span>Save a replay with your hotkey, or import videos you already have.</span></div>`
 }
 const days=Array.from({length:7},(_,i)=>{const date=new Date(Date.now()-(6-i)*864e5);return{key:date.toDateString(),label:new Intl.DateTimeFormat(undefined,{weekday:'short'}).format(date),n:0}});
 all.forEach(clip=>{const day=days.find(item=>item.key===dayKey(clip.modifiedAt));if(day)day.n++});
 const max=Math.max(1,...days.map(day=>day.n));
 $('homeBars').innerHTML=days.map(day=>`<div class="bar"><div class="col"><i style="height:${Math.max(4,day.n/max*100)}%"></i></div><span>${day.n}</span><small>${esc(day.label)}</small></div>`).join('');
 const top=childFolders(''),list=$('homeFolders');
 list.innerHTML=top.length?top.map(folder=>{const n=all.filter(clip=>clip.folder===folder||clip.folder.startsWith(`${folder}/`)).length;return `<button type="button" data-go="${esc(folder)}"><span class="fic">${folderSvg()}</span><span>${esc(folderLabel(folder))}</span><small>${n}</small></button>`}).join(''):'<p class="mut">No folders yet.</p>';
 list.querySelectorAll('[data-go]').forEach(button=>button.onclick=()=>goFolder(button.dataset.go));
 const recentBox=$('homeRecent');recentBox.replaceChildren(...sorted.slice(0,6).map(card));
 $('homeRecentSection').hidden=!sorted.length;
 const favBox=$('homeFavs');$('homeFavCount').textContent=String(favorites.length);
 if(favorites.length){favBox.className='grid home-grid';favBox.replaceChildren(...favorites.slice(0,6).map(card))}
 else{favBox.className='';favBox.innerHTML='<div class="efav"><b>No favorites yet</b><span>Tap the star on a clip to pin it here.</span></div>'}
 syncMobileNav()
}
function allFolderPaths(){
 const set=new Set();
 for(const group of groups){let path='';for(const part of String(group.folder||'').split('/').filter(Boolean)){path=path?`${path}/${part}`:part;set.add(path)}}
 return [...set].sort((a,b)=>a.localeCompare(b,undefined,{sensitivity:'base'}))
}
function moveLocationHtml(clip){
 const label=clip.folder?String(clip.folder).split('/').map(folderLabel).join(' / '):'Library';
 return `<div class="field loc-field"><span>Location</span><button class="loc" type="button" id="moveLocation" aria-haspopup="dialog">${folderSvg()}<span>${esc(label)}</span><em>Move</em></button><input type="hidden" id="moveFolder" value=""></div>`
}
function stepDetail(delta){
 if(!activeClip)return;
 const index=detailList.findIndex(item=>item.filename===activeClip.filename),next=detailList[index+delta];
 if(index>=0&&next)openDetail(next)
}
function formatRuler(seconds){seconds=Math.max(0,Math.round(seconds));return seconds<60?`${seconds}s`:`${Math.floor(seconds/60)}:${String(seconds%60).padStart(2,'0')}`}
function decorateDetail(clip){
 const root=document.getElementById('clipPlayerRoot'),stage=root?.querySelector('.clip-player-stage');
 if(!stage)return;
 const index=detailList.findIndex(item=>item.filename===clip.filename),total=detailList.length;
 stage.insertAdjacentHTML('beforeend',`<div class="stage-title"><b>${esc(cleanName(clip.name))}</b><span>${esc(clipDate(clip.modifiedAt))} · ${bytes(clip.size)}</span></div>`+(index>=0&&total>1?`<div class="stage-nav"><button type="button" aria-label="Previous clip" data-step="-1" ${index<=0?'disabled':''}>${backSvg()}</button><span>${index+1} / ${total}</span><button type="button" aria-label="Next clip" data-step="1" ${index>=total-1?'disabled':''}>${chevronSvg()}</button></div>`:''));
 stage.querySelectorAll('[data-step]').forEach(button=>button.onclick=event=>{event.preventDefault();event.stopPropagation();stepDetail(Number(button.dataset.step))});
 document.getElementById('moveLocation')?.addEventListener('click',()=>openMovePicker(clip));
 const media=document.getElementById('clipPlayerVideo');
 if(media){const sync=()=>stage.classList.toggle('is-playing',!media.paused&&!media.ended);['play','playing','pause','ended','emptied'].forEach(name=>media.addEventListener(name,sync));sync()}
 decorateFullscreen(clip);
 const seek=document.getElementById('clipPlayerSeek'),video=document.getElementById('clipPlayerVideo');
 if(seek&&video&&!root.querySelector('.tl-ruler')){
  const ruler=document.createElement('div');ruler.className='tl-ruler';ruler.setAttribute('aria-hidden','true');
  (seek.closest('.clip-player-timeline')||seek).after(ruler);
  const fill=()=>{const d=video.duration;if(Number.isFinite(d)&&d>0)ruler.innerHTML=[0,.25,.5,.75,1].map(f=>`<span>${formatRuler(d*f)}</span>`).join('')};
  video.addEventListener('loadedmetadata',fill);video.addEventListener('durationchange',fill);fill()
 }
}
function openMovePicker(clip){
 let picker=document.getElementById('movePicker');
 if(!picker){
  picker=document.createElement('div');picker.id='movePicker';picker.className='cmd-palette';picker.hidden=true;
  picker.innerHTML='<div class="cmd-box" role="dialog" aria-modal="true" aria-label="Move to folder" tabindex="-1"><div class="ph">Move to folder</div><ul id="movePickerList" role="listbox"></ul></div>';
  document.body.append(picker);
  picker.addEventListener('pointerdown',event=>{if(event.target===picker)picker.hidden=true});
  picker.addEventListener('keydown',event=>{event.stopPropagation();if(event.key==='Escape'){event.preventDefault();picker.hidden=true}});
  picker.querySelector('#movePickerList').addEventListener('click',event=>{
   const li=event.target.closest('li[data-path]');if(!li||li.classList.contains('on'))return;
   const input=document.getElementById('moveFolder');if(!input)return;
   picker.hidden=true;input.value=li.dataset.path;moveClip()
  })
 }
 picker.querySelector('#movePickerList').innerHTML=allFolderPaths().map(path=>{const depth=path.split('/').length-1,current=path===clip.folder;return `<li role="option" data-path="${esc(path)}" class="${current?'on':''}" style="padding-left:${12+depth*20}px"><span class="pi">${folderSvg()}</span><span>${esc(folderLabel(path.split('/').pop()))}</span>${current?'<small>Current</small>':''}</li>`}).join('')||'<li class="none">No folders yet</li>';
 picker.hidden=false;picker.querySelector('.cmd-box').focus()
}
/* ---------- Thumbnails: one still frame per clip, extracted lazily, 2 at a time, cached ---------- */
const thumbCache=new Map(),thumbFailed=new Set(),thumbPending=new Map(),thumbStack=[],thumbTargets=new WeakMap();
let thumbActive=0,thumbObserver=null,thumbDbPromise=null;
const THUMB_CONCURRENCY=2,THUMB_WIDTH=360;
function thumbKey(clip){return `${clip.filename}|${clip.size||0}|${clip.modifiedAt||0}`}
function thumbDb(){
 thumbDbPromise||(thumbDbPromise=new Promise(resolve=>{try{const request=indexedDB.open('y4h-clip-thumbs',1);request.onupgradeneeded=()=>request.result.createObjectStore('thumbs');request.onsuccess=()=>resolve(request.result);request.onerror=()=>resolve(null)}catch{resolve(null)}}));
 return thumbDbPromise
}
async function thumbGet(key){const db=await thumbDb();if(!db)return null;return new Promise(resolve=>{try{const request=db.transaction('thumbs').objectStore('thumbs').get(key);request.onsuccess=()=>resolve(request.result||null);request.onerror=()=>resolve(null)}catch{resolve(null)}})}
async function thumbPut(key,value){const db=await thumbDb();if(!db)return;try{db.transaction('thumbs','readwrite').objectStore('thumbs').put(value,key)}catch{}}
function paintThumb(canvas,source){
 if(!canvas||!source)return;
 canvas.width=source.width;canvas.height=source.height;
 canvas.getContext('2d').drawImage(source,0,0);
 canvas.classList.add('ready')
}
function rememberThumb(key,canvas){
 thumbCache.set(key,canvas);
 if(thumbCache.size>600)thumbCache.delete(thumbCache.keys().next().value)
}
function extractFrame(clip){
 return new Promise(resolve=>{
  const video=document.createElement('video');
  video.muted=true;video.playsInline=true;video.preload='metadata';
  let finished=false;
  const finish=value=>{
   if(finished)return;finished=true;clearTimeout(timer);
   video.removeAttribute('src');try{video.load()}catch{}
   resolve(value)
  };
  const timer=setTimeout(()=>finish(null),9000);
  video.addEventListener('error',()=>finish(null));
  video.addEventListener('loadedmetadata',()=>{try{video.currentTime=Math.min(.1,(video.duration||1)/2)}catch{finish(null)}});
  video.addEventListener('seeked',()=>{
   try{
    const width=THUMB_WIDTH,height=Math.max(1,Math.round(width*(video.videoHeight||9)/(video.videoWidth||16)));
    const canvas=document.createElement('canvas');canvas.width=width;canvas.height=height;
    canvas.getContext('2d').drawImage(video,0,0,width,height);
    finish(canvas)
   }catch{finish(null)}
  });
  video.src=url(clip.filename)
 })
}
function pumpThumbs(){
 while(thumbActive<THUMB_CONCURRENCY&&thumbStack.length){
  const item=thumbStack.pop();
  if(![...item.canvases].some(canvas=>canvas.isConnected)){thumbPending.delete(item.key);continue}
  item.started=true;thumbActive++;
  const run=async()=>{
   const frame=await extractFrame(item.clip);
   if(frame){
    rememberThumb(item.key,frame);
    item.canvases.forEach(canvas=>canvas.isConnected&&paintThumb(canvas,frame));
    try{thumbPut(item.key,frame.toDataURL('image/jpeg',.72))}catch{/* tainted canvas: keep the in-memory cache only */}
   }else thumbFailed.add(item.key);
   thumbPending.delete(item.key);thumbActive--;pumpThumbs()
  };
  'requestIdleCallback' in window?requestIdleCallback(run,{timeout:700}):setTimeout(run,30)
 }
}
function cancelThumb(clip,canvas){
 const key=thumbKey(clip),item=thumbPending.get(key);
 if(!item||item.started)return;
 item.canvases.delete(canvas);
 if(!item.canvases.size){const index=thumbStack.indexOf(item);if(index>=0)thumbStack.splice(index,1);thumbPending.delete(key)}
}
async function requestThumb(clip,canvas){
 const key=thumbKey(clip);
 if(thumbFailed.has(key))return;
 const cached=thumbCache.get(key);
 if(cached){paintThumb(canvas,cached);return}
 const pending=thumbPending.get(key);
 if(pending){pending.canvases.add(canvas);return}
 const item={clip,key,canvases:new Set([canvas])};
 thumbPending.set(key,item);
 const stored=await thumbGet(key);
 if(thumbPending.get(key)!==item)return;
 if(stored){
  const image=new Image();
  image.onload=()=>{const copy=document.createElement('canvas');copy.width=image.naturalWidth;copy.height=image.naturalHeight;copy.getContext('2d').drawImage(image,0,0);rememberThumb(key,copy);item.canvases.forEach(target=>target.isConnected&&paintThumb(target,copy));thumbPending.delete(key)};
  image.onerror=()=>{thumbStack.push(item);pumpThumbs()};
  image.src=stored;return
 }
 thumbStack.push(item);pumpThumbs()
}
function attachFrameThumb(el,clip){
 const preview=el.querySelector('.preview');if(!preview)return;
 const canvas=document.createElement('canvas');canvas.className='preview-frame';canvas.setAttribute('aria-hidden','true');
 preview.prepend(canvas);
 const cached=thumbCache.get(thumbKey(clip));
 if(cached){paintThumb(canvas,cached);return}
 thumbObserver||(thumbObserver=new IntersectionObserver(entries=>{
  for(const entry of entries){
   const target=thumbTargets.get(entry.target);if(!target)continue;
   if(target.canvas.classList.contains('ready')){thumbObserver.unobserve(entry.target);thumbTargets.delete(entry.target);continue}
   clearTimeout(target.timer);
   if(entry.isIntersecting)target.timer=setTimeout(()=>requestThumb(target.clip,target.canvas),140);
   else cancelThumb(target.clip,target.canvas)
  }
 },{rootMargin:'250px 0px'}));
 thumbTargets.set(el,{clip,canvas});thumbObserver.observe(el)
}
function parseCssColor(value){
 value=String(value||'').trim();
 let m=value.match(/^#([0-9a-f]{3})$/i);if(m)return m[1].split('').map(c=>parseInt(c+c,16));
 m=value.match(/^#([0-9a-f]{6})/i);if(m)return[0,2,4].map(i=>parseInt(m[1].slice(i,i+2),16));
 m=value.match(/rgba?\(\s*([\d.]+)[,\s]+([\d.]+)[,\s]+([\d.]+)/i);if(m)return[+m[1],+m[2],+m[3]];
 return null
}
function syncAccentContrast(){
 const root=document.documentElement;
 if(DEMO_ACCENT&&root.style.getPropertyValue('--accent').trim()!==DEMO_ACCENT)root.style.setProperty('--accent',DEMO_ACCENT);
 const rgb=parseCssColor(getComputedStyle(root).getPropertyValue('--accent'));
 if(!rgb)return;
 const lin=v=>{v/=255;return v<=.03928?v/12.92:Math.pow((v+.055)/1.055,2.4)};
 const lum=.2126*lin(rgb[0])+.7152*lin(rgb[1])+.0722*lin(rgb[2]);
 const onWhite=1.05/(lum+.05),onDark=(lum+.05)/.054,on=onDark>onWhite?'#0b0c10':'#ffffff';
 if(root.style.getPropertyValue('--on-accent').trim()!==on)root.style.setProperty('--on-accent',on)
}
function installAccentContrast(){
 syncAccentContrast();
 new MutationObserver(syncAccentContrast).observe(document.documentElement,{attributes:true,attributeFilter:['style']})
}
/* ---------- Multi-select: floating action bar instead of a bar squeezed into the toolbar ---------- */
function openBulkFolderPicker(){
 const selected=allClips().filter(clip=>bulkSelectedClipPaths.has(String(clip.filename)));
 if(!selected.length)return;
 let picker=document.getElementById('bulkPicker');
 if(!picker){
  picker=document.createElement('div');picker.id='bulkPicker';picker.className='cmd-palette';picker.hidden=true;
  picker.innerHTML='<div class="cmd-box" role="dialog" aria-modal="true" aria-label="Move selected clips" tabindex="-1"><div class="ph" id="bulkPickerTitle"></div><ul id="bulkPickerList" role="listbox"></ul></div>';
  document.body.append(picker);
  picker.addEventListener('pointerdown',event=>{if(event.target===picker)picker.hidden=true});
  picker.addEventListener('keydown',event=>{event.stopPropagation();if(event.key==='Escape'){event.preventDefault();picker.hidden=true}});
  picker.querySelector('#bulkPickerList').addEventListener('click',event=>{
   const li=event.target.closest('li[data-path]');if(!li||li.classList.contains('on'))return;
   const select=document.getElementById('bulkClipDestination');if(!select)return;
   const path=li.dataset.path;
   if(![...select.options].some(option=>option.value===path))select.insertAdjacentHTML('beforeend',`<option value="${esc(path)}">${esc(folderLabel(path))}</option>`);
   select.value=path;picker.hidden=true;
   document.getElementById('bulkClipMove')?.click()
  })
 }
 picker.querySelector('#bulkPickerTitle').textContent=`Move ${selected.length} clip${selected.length===1?'':'s'} to…`;
 picker.querySelector('#bulkPickerList').innerHTML=allFolderPaths().map(path=>{
  const depth=path.split('/').length-1,same=selected.every(clip=>clip.folder===path);
  return `<li role="option" data-path="${esc(path)}" class="${same?'on':''}" style="padding-left:${12+depth*20}px"><span class="pi">${folderSvg()}</span><span>${esc(folderLabel(path.split('/').pop()))}</span>${same?'<small>Current</small>':''}</li>`
 }).join('')||'<li class="none">No folders yet</li>';
 picker.hidden=false;picker.querySelector('.cmd-box').focus()
}
function restyleBulkActions(){
 const panel=document.getElementById('bulkClipActions');
 if(!panel||panel.dataset.styled)return;
 panel.dataset.styled='1';
 document.body.append(panel);
 const clear=document.getElementById('bulkClipClear');
 clear.setAttribute('aria-label','Clear selection');clear.title='Clear selection (Esc)';
 clear.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><path d="M6 6l12 12M18 6 6 18"/></svg>';
 panel.prepend(clear);
 const realMove=document.getElementById('bulkClipMove'),trash=document.getElementById('bulkClipTrash');
 const move=document.createElement('button');move.type='button';move.id='bulkClipMoveTo';move.className='btn';
 move.innerHTML=`${folderSvg()}<span>Move to…</span>`;
 trash.before(move);
 const mirror=()=>{move.disabled=!!realMove?.disabled};
 if(realMove)new MutationObserver(mirror).observe(realMove,{attributes:true,attributeFilter:['disabled']});
 mirror();
 move.onclick=openBulkFolderPicker;
 document.addEventListener('keydown',event=>{
  if(event.key!=='Escape'||!bulkSelectedClipPaths.size)return;
  if(event.target.matches?.('input:not(.clip-select),select,textarea'))return;
  if(document.querySelector('.clip-details-wrap.open,#detail.open,#cmdPalette:not([hidden]),#movePicker:not([hidden]),#bulkPicker:not([hidden])'))return;
  document.getElementById('bulkClipClear')?.click()
 })
}
/* ---------- Fullscreen: video fills the whole screen, controls appear on mouse move and fade out (YouTube / Medal style) ---------- */
function installFullscreenOverlay(){
 let timer=0;
 const root=()=>document.getElementById('clipPlayerRoot');
 const inFullscreen=r=>!!r&&document.fullscreenElement===r;
 const hideNow=()=>{
  const r=root();if(!inFullscreen(r))return;
  const video=r.querySelector('video');
  if(!video||video.paused||video.ended)return;
  if(r.querySelector('.clip-player-controls:hover,.fs-top:hover,#clipPlayerSpeedMenu:not([hidden])')){schedule();return}
  r.classList.remove('fs-ui');r.classList.add('fs-idle')
 };
 const schedule=()=>{clearTimeout(timer);timer=setTimeout(hideNow,2600)};
 const show=()=>{
  const r=root();if(!inFullscreen(r))return;
  r.classList.add('fs-ui');r.classList.remove('fs-idle');
  const video=r.querySelector('video');
  if(video&&!video.paused&&!video.ended)schedule();else clearTimeout(timer)
 };
 ['mousemove','pointerdown','touchstart','wheel'].forEach(type=>document.addEventListener(type,show,{passive:true}));
 document.addEventListener('keydown',event=>{
  show();
  if(event.key.toLowerCase()!=='f'||event.ctrlKey||event.metaKey||event.altKey)return;
  if(event.target.matches?.('input,textarea,select'))return;
  if(!document.getElementById('detail')?.classList.contains('open'))return;
  event.preventDefault();document.getElementById('clipPlayerFullscreen')?.click()
 });
 document.addEventListener('fullscreenchange',()=>{
  const r=root();if(!r)return;
  const on=inFullscreen(r);
  r.classList.toggle('is-fs',on);
  if(on)show();else{clearTimeout(timer);r.classList.remove('fs-ui','fs-idle')}
 });
 window.__fsShow=show
}
function decorateFullscreen(clip){
 const root=document.getElementById('clipPlayerRoot'),stage=root?.querySelector('.clip-player-stage'),video=document.getElementById('clipPlayerVideo');
 if(!root||!stage||root.querySelector('.fs-top'))return;
 root.insertAdjacentHTML('beforeend',`<div class="fs-top"><div><b>${esc(cleanName(clip.name))}</b><span>${esc(clipDate(clip.modifiedAt))} · ${bytes(clip.size)}</span></div><button class="fs-exit" type="button" aria-label="Exit fullscreen" title="Exit fullscreen (Esc)"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><path d="M6 6l12 12M18 6 6 18"/></svg></button></div>`);
 root.querySelector('.fs-exit').onclick=()=>document.exitFullscreen?.()?.catch(()=>{});
 stage.addEventListener('dblclick',event=>{if(event.target.closest?.('button,input,select,a'))return;document.getElementById('clipPlayerFullscreen')?.click()});
 if(video)['play','pause','ended'].forEach(type=>video.addEventListener(type,()=>window.__fsShow?.()))
}
async function initializeClipManager(){
 if(!TEMPORARY_OFFLINE_MODE&&!LOCAL_NO_LICENSE_MODE){
  try{
   if(typeof window.nativeValidateClipSession!=='function')throw new Error('Discord session verification is unavailable.');
   let timeoutId;
   let authorization;
   try{
    authorization=reply(await Promise.race([
     Promise.resolve().then(()=>window.nativeValidateClipSession()),
     new Promise((_,reject)=>{timeoutId=setTimeout(
      ()=>reject(new Error('Discord session verification did not respond within 15 seconds.')),15000)})
    ]));
   }finally{clearTimeout(timeoutId)}
   if(!authorization?.success)throw new Error(authorization?.error||'Sign in with Discord to use Y4hrware Clip.');
  }catch(error){
   const app=document.querySelector('.app');
   if(app){
    app.replaceChildren();
    const panel=document.createElement('main');
    panel.style.cssText='min-height:100vh;display:grid;place-content:center;gap:14px;padding:32px;background:#121212;color:#eee;font:16px Inter,Segoe UI,sans-serif;text-align:center';
    const title=document.createElement('h1');
    title.textContent='Discord sign-in required';
    const message=document.createElement('p');
    message.textContent=error?.message||'Sign in with Discord in Y4hrware or the Launcher, then reopen Y4hrware Clip.';
    const close=document.createElement('button');
    close.type='button';
    close.textContent='Close';
    close.style.cssText='justify-self:center;padding:10px 22px;border:1px solid #444;border-radius:8px;background:#222;color:#eee;cursor:pointer';
    close.addEventListener('click',()=>window.appClose?.());
    panel.append(title,message,close);
    app.append(panel);
   }
   return;
  }
 }
 enhanceClipShell();enhanceClipDashboard();ensureRecorderErrorDetail();installAccentContrast();installFullscreenOverlay();installClipDateFilter();installHomePage();installViewToggle();installCommandPalette();installMobileNav();ensureAdvancedSettings();
 const autoRow=document.getElementById('autoRecord')?.closest('.setting-row');
 if(autoRow){autoRow.querySelector('b').textContent='Start recording at launch';autoRow.querySelector('span').textContent='Recorder turns on as soon as the app opens'}
 loadRecorder();await loadClipSettings();await applyMainTheme();syncSettingsControls();
 const toolbarSort=document.getElementById('toolbarSort');if(toolbarSort)toolbarSort.value=clipSettings.sortOrder;
 await refresh();await autoStartRecorder();recordPoll=setInterval(status,1500);
 themePoll=setInterval(()=>applyMainTheme().catch(error=>console.error('Could not sync shared Y4hrware appearance settings:',error)),10000);
 sendClipUsageHeartbeat();setInterval(sendClipUsageHeartbeat,60000)
}
installStyledSelects();
installClipBulkActions();
restyleBulkActions();
if(TEMPORARY_OFFLINE_MODE){
 const disableOnlineSharing=()=>document.querySelectorAll('.clip-share,#detailShare,#detailUnshare').forEach(button=>{
  button.disabled=true;
  button.title='Clip sharing is temporarily unavailable.';
 });
 new MutationObserver(disableOnlineSharing).observe(document.body,{childList:true,subtree:true});
 disableOnlineSharing();
}
initializeClipManager();
