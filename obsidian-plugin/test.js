'use strict';
const assert = require('node:assert/strict');
const Module = require('node:module');
const originalLoad = Module._load;
class Plugin {
  addRibbonIcon(icon, title, callback) { this.ribbon = { icon, title, callback }; }
  addCommand(command) { (this.commands ||= []).push(command); }
  registerObsidianProtocolHandler(action, handler) { (this.handlers ||= {})[action] = handler; }
}
let lastModal, requestImpl, expand;
const toggles = [];
function element() {
  return { classList: { toggle() {} }, setAttribute() {}, createEl: element, open: true, addEventListener(_, fn) { expand = () => fn(); }, empty() {} };
}
const buttons = [];
const Platform = { isMobileApp: false, isIosApp: false };
class Modal {
  constructor(app) { this.app = app; this.contentEl = element(); }
  open() { lastModal = this; this.onOpen(); }
  close() { this.onClose(); }
}
class Setting {
  setName() { return this; }
  addToggle(callback) {
    callback({ setValue() { return this; }, onChange(fn) { toggles.push(fn); return this; } });
    return this;
  }
  addText(callback) {
    callback({ inputEl: element(), setValue() { return this; }, setPlaceholder() { return this; }, onChange() { return this; } });
    return this;
  }
  addButton(callback) {
    const button = { setDisabled() { return this; }, setButtonText(text) { this.text = text; return this; }, setCta() { return this; }, onClick(click) { this.click = click; return this; } };
    callback(button); buttons.push(button); return this;
  }
}
class TFile {}
Module._load = function(name, ...args) {
  if (name === 'obsidian') return { Plugin, Modal, TFile, Notice: class {}, Platform, Setting, requestUrl: options => requestImpl(options) };
  return originalLoad.call(this, name, ...args);
};
const Keep = require('./main');
Module._load = originalLoad;
const { sessionUrl, noteName, importSnapshot } = Keep.testing;
const token = 'a'.repeat(32);
const base = `http://192.168.1.10:8765/${token}/`;
assert.equal(sessionUrl(base), base + 'document.md');
assert.equal(sessionUrl(base + 'document.md'), base + 'document.md');
assert.equal(sessionUrl(`http://kindle.local:8765/${token}/`), `http://kindle.local:8765/${token}/document.md`);
for (const bad of ['https://example.com/', `http://example.com/${token}/`, `http://user:pass@192.168.1.10/${token}/`, base + '?token=secret', base + '#x', base + 'document.txt', 'file:///tmp/note.md', 'http://10.1.1.2/short/']) assert.throws(() => sessionUrl(bad));
assert.equal(noteName('../folder/note.md'), '-folder-note');
assert.equal(noteName('中文笔记.md'), '中文笔记');
assert.equal(noteName('...'), 'KWriter import');

(async () => {
  const files = new Map([['中文笔记.md', 'existing']]);
  const app = { vault: {
    getAbstractFileByPath: path => files.has(path) ? { path } : null,
    create: async (path, text) => { assert(!files.has(path), 'never overwrite'); files.set(path, text); return { path }; },
  } };
  let calls = 0;
  const request = async options => {
    calls++;
    assert.equal(options.url, base + 'document.md');
    assert.equal(options.method, 'GET');
    assert.equal(options.throw, false);
    return { status: 200, headers: { 'content-type': 'text/markdown; charset=utf-8' }, text: '# 中文\n\n正文\n' };
  };
  const result = await importSnapshot(app, base, '中文笔记', request);
  assert.equal(result.path, '中文笔记 2.md');
  assert.equal(files.get('中文笔记.md'), 'existing');
  assert.equal(files.get(result.path), '# 中文\n\n正文\n');
  assert.equal(calls, 1);
  const count = files.size;
  for (const response of [{ status: 410 }, { status: 404 }, { status: 200, headers: { 'Content-Type': 'text/html' }, text: '<html>' }, { status: 200, text: '中'.repeat(3 * 1024 * 1024) }]) {
    await assert.rejects(importSnapshot(app, base, 'failed', async () => response));
    assert.equal(files.size, count);
  }
  await assert.rejects(importSnapshot(app, base, 'failed', async () => { throw new Error('includes-secret-token'); }), error => !error.message.includes('secret'));
  await assert.rejects(importSnapshot(app, 'bad', 'failed', request));
  assert.equal(calls, 1, 'invalid URL must not cause a request');
  const race = { vault: { getAbstractFileByPath: () => null, create: async () => { throw new Error('already exists'); } } };
  await assert.rejects(importSnapshot(race, base, 'race', request));
  const plugin = new Keep(); plugin.app = { workspace: { getActiveFile: () => null } }; plugin.onload();
  assert.equal(plugin.commands.length, 2);
  plugin.handlers['kwriter-import']({ url: base });
  assert.equal(lastModal.initialUrl, base + 'document.md');
  assert.equal(plugin.commands[1].checkCallback(true), false);
  const md = new TFile(); md.extension = 'md'; md.name = 'note.md';
  plugin.app.workspace.getActiveFile = () => md;
  assert.equal(plugin.commands[1].checkCallback(true), true);
  md.extension = 'pdf'; assert.equal(plugin.commands[1].checkCallback(true), false);
  md.extension = 'md';
  plugin.app.vault = { read: async file => { assert.equal(file, md); return '# Export\n中文\n'; } };
  assert.equal(plugin.commands[1].checkCallback(false), true);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(lastModal.filename, 'note.md');
  let blob, anchor, clicked = 0, removed = 0;
  URL.createObjectURL = value => { blob = value; return 'blob:mock-download'; };
  URL.revokeObjectURL = () => {};
  global.document = {
    createElement: name => { assert.equal(name, 'a'); return (anchor = { click() { clicked++; }, remove() { removed++; } }); },
    body: { appendChild() {} },
  };
  await buttons.find(button => button.text === '下载 Markdown').click();
  assert.equal(anchor.download, 'note.md');
  assert.equal(anchor.href, 'blob:mock-download');
  assert.equal(clicked, 1); assert.equal(removed, 1);
  assert.equal(await blob.text(), '# Export\n中文\n');
  let receive = false;
  const payloads = [];
  requestImpl = async ({ url, body }) => {
    if (url === base + 'status') return {status:200,text:'test.md\n'+Number(receive)+'\n20\n235'};
    assert.equal(url, base + 'inbox');
    payloads.push(body);
    return {status:200,text:body.split('\n')[0]};
  };
  const chapter = Object.assign(new TFile(), {name:'章节.md',extension:'md'});
  md.parent = { children: [md, chapter] };
  plugin.app.vault.read = async file => file === md ? 'text' : '第二章';
  plugin.handlers['kwriter-import']({ url:base });
  expand();
  toggles[1](true);
  const sendButton = buttons.filter(b => b.text === '发送所选').pop();
  await sendButton.click();
  assert.deepEqual(payloads, []);
  receive = true;
  await sendButton.click();
  assert.deepEqual(payloads, ['note.md\ntext','章节.md\n第二章']);
  plugin.commands[0].callback();
  assert.equal(lastModal.initialUrl,base+'document.md');
  const mobile = new Keep();
  Platform.isMobileApp = true;
  const mobileNotes = new Map();
  let opened;
  mobile.app = {
    workspace: {
      getActiveFile: () => md,
      getLeaf: () => ({ openFile: async file => { opened = file; } }),
    },
    vault: {
      read: async () => '手机改稿',
      getAbstractFileByPath: path => mobileNotes.get(path),
      create: async (path, text) => {
        const file = { path, text };
        mobileNotes.set(path, file);
        return file;
      },
    },
  };
  await mobile.onload();
  assert.equal(require('./manifest.json').isDesktopOnly, false);
  assert.equal(mobile.ribbon.title, '与 Kindle 互传');
  const mobileStart = buttons.length;
  mobile.handlers['kwriter-import']({ url: base });
  const mobileButtons = buttons.slice(mobileStart);
  assert(!mobileButtons.some(b => b.text === '下载 Markdown'));
  const mobilePost = requestImpl;
  requestImpl = async options => options.url === base + 'document.md'
    ? { status:200, text:'Kindle 原稿', headers: { 'Content-Type':'text/markdown' } }
    : mobilePost(options);
  await mobileButtons.find(b => b.text === '取回文稿').click();
  assert.equal(opened.text, 'Kindle 原稿');
  const sendStart = buttons.length;
  mobile.ribbon.callback();
  assert.equal(lastModal.initialUrl, base + 'document.md');
  await buttons.slice(sendStart).find(b => b.text === '发送所选').click();
  assert.equal(payloads.at(-1), 'note.md\n手机改稿');
  mobile.onunload();
  Platform.isMobileApp = false;
  Platform.isIosApp = true;
  await assert.rejects(Keep.testing.checkSession(base, async () => { throw new Error('offline'); }),
    /本地网络权限/);
  Platform.isIosApp = false;
  const nested = Object.assign(new TFile(), {path:'甲/一.md',name:'一.md',extension:'md'});
  assert.deepEqual(Keep.testing.collectNotes([nested,{children:[nested,{name:'附件.png'}]}]),[nested]);
  const menuPlugin = new Keep(), handlers = {};
  menuPlugin.app = {workspace:{on:(k,v)=>{handlers[k]=v;},getActiveFile:()=>null},
                    vault:{read:async note=>note.path}};
  menuPlugin.registerEvent=()=>{};
  await menuPlugin.onload();
  menuPlugin.session=base;menuPlugin.until=Date.now()+10000;
  const posted=[];
  requestImpl=async({url,body})=>{
    if(url===base+'status')return {status:200,text:'test.md\n1\n20\n200\n0\n0\n100'};
    posted.push(body);return {status:200,text:'ok'};
  };
  const menu={addItem:fn=>fn({setTitle(){return this},setIcon(){return this},onClick(cb){cb()}})};
  handlers['files-menu'](menu,[nested,{children:[nested]}]);
  await buttons.filter(b=>b.text==='发送所选').at(-1).click();
  assert.deepEqual(posted,['甲/一.md\n甲/一.md']);
  menuPlugin.onunload();
  const received=new Map([['甲/一.md','old']]);
  const vault={getAbstractFileByPath:p=>received.get(p),createFolder:async p=>received.set(p,true),
               create:async(p,v)=>received.set(p,v)};
  const packet=['甲/一.md','乙/一.md'].map(encodeURIComponent);
  const getBatch=async({url})=>({status:200,text:url.endsWith('/batch')?['7',...packet].join('\n'):url.split('/').pop()});
  assert.equal(await Keep.testing.importBatch({vault},base,()=>{},getBatch),2);
  assert.equal(received.get('甲/一.md'),'old');
  assert.equal(received.get('甲/一 2.md'),'0');
  assert.equal(received.get('乙/一.md'),'1');
  packet[1]=encodeURIComponent('../unsafe.md');
  await assert.rejects(Keep.testing.importBatch({vault},base,()=>{},getBatch));
  const events = {};
  const linked = new Keep();
  linked.app = { vault: { on: (name, handler) => { events[name] = handler; } } };
  linked.loadData = async () => ({links:[['一/甲.md','vabcdef 123']]});
  linked.saveData = async () => {};
  linked.registerEvent = () => {};
  await linked.onload();
  events.rename({path:'二'},'一');
  assert.equal(linked.links.get('二/甲.md'),'vabcdef 123');
  events.delete({path:'二/甲.md'});
  assert.equal(linked.links.size,0);
  plugin.onunload();
  assert.equal(plugin.session,'');
  await assert.rejects(Keep.testing.checkSession(base,async()=>({status:200,text:'bad'})));
  await assert.rejects(Keep.testing.sendNote(base,'bad.md','中'.repeat(400000)));
  if (process.env.KWRITER_NATIVE_TEST_URL) {
    const check = () => Keep.testing.checkSession(process.env.KWRITER_NATIVE_TEST_URL, async options => {
      const reply = await fetch(options.url, { redirect:'error' });
      return {status:reply.status,text:await reply.text()};
    });
    const details = await check();
    assert.equal(details.name, '原生文稿.md');
    assert.equal(details.receive,true);
    assert.equal(details.remaining,100);
    const send = text => Keep.testing.sendNote(process.env.KWRITER_NATIVE_TEST_URL, '回传.md', text, async options => {
      const reply = await fetch(options.url, { method: options.method, body: options.body, redirect: 'error' });
      return {status:reply.status, text:await reply.text()};
    });
    assert.equal(await send('原文'), '回传.md');
    assert.equal(await send('原文'), '回传.md');
    assert.equal(await send('新版'.repeat(5000)), '回传 2.md');
    assert.equal((await check()).remaining,98);
    let revision;
    const imported = await importSnapshot(app, process.env.KWRITER_NATIVE_TEST_URL, '', async options => {
      const reply = await fetch(options.url, { method: options.method, redirect: 'error' });
      return {status:reply.status, headers:Object.fromEntries(reply.headers), text:await reply.text()};
    }, (path, tag) => { revision = tag; });
    assert.match(revision,/^v[A-Za-z0-9]{6} \d+$/);
    await Keep.testing.sendNote(process.env.KWRITER_NATIVE_TEST_URL,'改名后.md','改稿\n新内容。',async options => {
      const reply = await fetch(options.url,{method:'POST',body:options.body,redirect:'error'});
      return {status:reply.status,text:await reply.text()};
    },revision,Date.now());
    assert.equal(imported.path, '原生文稿.md');
    assert.equal(files.get(imported.path), '原生笔记\n中文原稿。\n');
  }
  console.log('Obsidian: local URLs, UTF-8 import, non-overwrite, failures, limits, commands and explicit download PASS');
})().catch(error => { console.error(error); process.exitCode = 1; });
