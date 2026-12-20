/* SPDX-License-Identifier: AGPL-3.0-only */
'use strict';
const { Plugin, Modal, Notice, Platform, Setting, TFile, requestUrl } = require('obsidian');
const MAX_BYTES = 8 * 1024 * 1024;

function sessionUrl(input) {
  let url;
  try { url = new URL(input.trim()); } catch (_) { throw new Error('请粘贴 Kindle 上的完整会话地址。'); }
  const host = url.hostname;
  const parts = host.split('.').map(Number);
  const ipv4 = parts.length === 4 && parts.every(n => Number.isInteger(n) && n >= 0 && n <= 255);
  const local = host === 'localhost' || host.endsWith('.local') || (ipv4 &&
    (parts[0] === 10 || parts[0] === 127 || (parts[0] === 192 && parts[1] === 168) ||
     (parts[0] === 172 && parts[1] >= 16 && parts[1] <= 31) || (parts[0] === 169 && parts[1] === 254)));
  if (url.protocol !== 'http:' || !local || url.username || url.password || url.search || url.hash ||
      !/^\/[a-f\d]{32}\/(?:document\.md)?$/i.test(url.pathname)) {
    throw new Error('请使用 Kindle 显示的完整局域网地址，含末尾斜杠。');
  }
  url.pathname = url.pathname.replace(/(?:document\.md)?$/, 'document.md');
  return url.href;
}

function noteName(input) {
  const name = input.trim().replace(/\.md$/i, '').replace(/[\\/:*?"<>|\x00-\x1f]/g, '-').replace(/^\.+/, '').slice(0, 100).trim();
  return name || 'KWriter import';
}

async function importSnapshot(app, input, title, request = requestUrl, remember) {
  const url = sessionUrl(input);
  let response;
  try { response = await request({ url, method: 'GET', headers: { Accept: 'text/markdown, text/plain' }, throw: false }); }
  catch (_) { throw new Error('Cannot reach KWriter. Check Wi-Fi and start a fresh LAN session.'); }
  if (response.status === 409) throw new Error('已切换文稿，请在 Kindle 按 Ctrl+Shift+E 重新分享。');
  if (response.status !== 200) {
    throw new Error(response.status === 410 ? 'This KWriter session expired. Start a new LAN session.' : 'KWriter did not return a document. Check the session URL.');
  }
  const type = Object.entries(response.headers || {}).find(([key]) => key.toLowerCase() === 'content-type');
  if (type && !/^(text\/(markdown|plain)|application\/octet-stream)(?:;|$)/i.test(type[1])) {
    throw new Error('The session returned an unexpected document type.');
  }
  if (typeof response.text !== 'string' || new TextEncoder().encode(response.text).byteLength > MAX_BYTES) {
    throw new Error('The document exceeds the 8 MiB import limit.');
  }
  const disposition = Object.entries(response.headers || {}).find(([key]) => key.toLowerCase() === 'content-disposition');
  let originalName = '';
  if (disposition) {
    const encoded = /(?:^|;)\s*filename\*=utf-8''([^;\s]+)/i.exec(disposition[1]);
    if (encoded) {
      try { originalName = decodeURIComponent(encoded[1]); } catch (_) { /* use fallback name */ }
    }
  }
  const name = noteName(title.trim() || originalName);
  let path = `${name}.md`;
  for (let n = 2; app.vault.getAbstractFileByPath(path); n++) path = `${name} ${n}.md`;
  // Vault.create fails if another action wins this name; never use modify/append.
  const file = await app.vault.create(path, response.text);
  const revision = Object.entries(response.headers || {}).find(([key]) => key.toLowerCase() === 'x-kwriter-revision');
  if (remember && revision && /^v[A-Za-z0-9]{6} \d{1,20}$/.test(revision[1])) {
    try { await remember(file.path, revision[1]); }
    catch (_) { new Notice('已取回文稿，关联保存失败。回传时将作为普通副本。'); }
  }
  return file;
}

async function sendNote(input, filename, text, request = requestUrl, revision, mtime, folder = '') {
  const url = sessionUrl(input).replace(/document\.md$/, 'inbox');
  const encoder = new TextEncoder();
  if (encoder.encode(text).length > 1024 * 1024) throw new Error('每篇最多 1 MiB。');
  let stem = '';
  for (const c of noteName(filename)) {
    if (encoder.encode(stem + c).length > 137) break;
    stem += c;
  }
  const tag = /^v[A-Za-z0-9]{6} \d{1,20}$/.test(revision) ?
    '\t' + revision + ' ' + Math.floor((mtime || 0) / 1000) : '';
  let reply;
  try {
    reply = await request({ url, method: 'POST', body: folder + stem + '.md' + tag + '\n' + text,
      contentType: 'text/plain; charset=utf-8', throw: false });
  } catch (_) { throw new Error('无法连接 Kindle，请检查会话和 Wi-Fi。'); }
  if (reply.status !== 200) throw new Error('检查接收开关、文件名和可用空间。');
  return reply.text;
}

function collectNotes(entries) {
  const notes = new Map();
  function visit(file) {
    if (file instanceof TFile) {
      if (file.extension === 'md') notes.set(file.path || file.name, file);
    } else if (file.children) {
      for (const child of file.children) if (!child.name.startsWith('.')) visit(child);
    }
  }
  entries.forEach(visit);
  return [...notes.values()];
}

async function importBatch(app, input, progress, request = requestUrl) {
  const base = sessionUrl(input).replace(/document\.md$/, 'batch');
  const get = async url => {
    const reply = await request({url, method:'GET', throw:false});
    if (reply.status !== 200) throw new Error('清单已变化或会话失效，请重新检查连接。');
    return reply.text;
  };
  const [generation, ...items] = (await get(base)).split('\n');
  if (!/^\d+$/.test(generation) || !items.length || items.length > 100) throw new Error('请先在 Kindle 按 B 加入文稿或按两次 F 共享目录。');
  const paths = items.map(item => {
    const path = decodeURIComponent(item);
    const parts = path.split('/');
    if (parts.some(p => !p || p.startsWith('.') || /[\\:*?"<>|\x00-\x1f]|[. ]$/.test(p)) || !/\.(md|txt)$/i.test(path))
      throw new Error('清单包含不支持的路径。');
    return parts;
  });
  let done = 0, bytes = 0;
  const vault = app.vault;
  for (const parts of paths) {
    if (progress(done, paths.length) === false) return done;
    try {
      const text = await get(base+'/'+generation+'/'+done);
      bytes += new TextEncoder().encode(text).length;
      if (bytes > MAX_BYTES) throw new Error('总大小超过 8 MiB。');
      const stem = parts.pop().replace(/\.md$/i, '');
      let dir = '';
      for (const part of parts) {
        if (!vault.getAbstractFileByPath(dir+part)) await vault.createFolder(dir+part);
        dir += part+'/';
      }
      let path = dir+stem+'.md';
      for (let i=2; vault.getAbstractFileByPath(path); i++) path=dir+stem+' '+i+'.md';
      await vault.create(path,text);
      done++;
    } catch (e) { throw new Error('已取回 '+done+' 篇，停在 '+decodeURIComponent(items[done])+'。'+e.message); }
  }
  return done;
}

class TransferModal extends Modal {
  constructor(plugin, initialUrl = '', entries = null) {
    super(plugin.app);
    this.plugin = plugin;
    this.entries = entries;
    this.initialUrl = initialUrl || (plugin.until > Date.now() ? plugin.session : '');
  }
  onOpen() {
    const root = this.contentEl;
    const mobile = this.plugin.mobile;
    root.classList.toggle('kwriter-transfer-mobile', mobile);
    const file = this.app.workspace.getActiveFile();
    const active = file instanceof TFile && file.extension === 'md' ? file : null;
    root.createEl('h2', { text: '与 Kindle 互传' });
    root.createEl('p', { text: mobile
      ? '同一 Wi-Fi 下，扫描 Kindle 互传页的二维码，或粘贴会话地址。'
      : '两端连接同一可信 Wi-Fi。在 Kindle 打开文稿，按 Ctrl+Shift+E。' });
    let input = this.initialUrl, title = '';
    const status = root.createEl('p', { text: '粘贴完整地址后检查连接。地址只在本次会话中暂存。' });
    status.setAttribute('role', 'status');
    const buttons = [];
    const action = (setting, label, run) => setting.addButton(button => {
      buttons.push(button);
      button.setButtonText(label).onClick(async () => {
        if (this.busy) return;
        this.busy = true;
        buttons.forEach(b => b.setDisabled(true));
        status.textContent = '处理中…';
        try { await run(); }
        catch (error) { status.textContent = error.message || '操作失败，请检查连接。'; }
        finally {
          buttons.forEach(b => b.setDisabled(false));
          this.busy = false;
        }
      });
    });
    const connect = async () => {
      const url = sessionUrl(input);
      const info = await checkSession(url);
      if (this.closed || url !== sessionUrl(input)) throw new Error('地址已更改，请重新连接。');
      this.plugin.session = url;
      this.plugin.until = Date.now() + 1000 * info.seconds;
      clearTimeout(this.plugin.timer);
      this.plugin.timer = setTimeout(() => this.plugin.clearSession(), 1000 * info.seconds);
      status.textContent = 'Kindle 快照 · ' + info.name + '　' +
        (info.receive ? '可接收 ' + info.remaining + ' 篇' : '仅可取稿，按 I 开启接收') +
        '　剩余约 ' + Math.ceil(info.seconds / 60) + ' 分钟';
      if (info.stale) status.textContent = '已切换文稿，请在 Kindle 按 Ctrl+Shift+E 更新。';
      if (info.batch) status.textContent += '　清单 '+info.batch+' 篇';
      return { url, info };
    };
    const address = new Setting(root).setName('Kindle 会话地址').addText(t => {
      t.setValue(input).setPlaceholder('http://192.168.…/…/').onChange(v => {
        input = v;
        status.textContent = '请检查连接';
      });
      t.inputEl.setAttribute('inputmode', 'url');
      t.inputEl.setAttribute('autocapitalize', 'off');
      t.inputEl.setAttribute('autocorrect', 'off');
      t.inputEl.setAttribute('spellcheck', 'false');
      t.inputEl.setAttribute('aria-label', 'Kindle 会话地址');
    });
    action(address, '检查连接', connect);
    root.createEl('h3', { text: 'Kindle → Obsidian' });
    root.createEl('p', { text: '取回 Kindle 互传页显示的文稿，在当前库根目录新建笔记。同名自动编号。' });
    const inbound = new Setting(root).setName('新笔记名').addText(t => t.setPlaceholder('沿用原文件名').onChange(v => { title = v; }));
    action(inbound, '取回文稿', async () => {
      const { url } = await connect();
      const note = await importSnapshot(this.app, url, title, requestUrl, async (path, revision) => {
        this.plugin.links.set(path, revision);
        await this.plugin.persistLinks();
      });
      new Notice('已保存到 ' + note.path);
      this.close();
      await this.app.workspace.getLeaf(false).openFile(note);
    });
    action(new Setting(root).setName('Kindle 按 B 加入本篇，按两次 F 共享目录'), '取回清单', async () => {
      const {url,info} = await connect();
      if (!info.batch) throw new Error('清单为空，请在 KWriter 0.3.26 或以上版本添加。');
      const count = await importBatch(this.app,url,(n,total)=>{
        status.textContent='取回中 '+(n+1)+' / '+total;
        return !this.closed;
      });
      status.textContent='已取回 '+count+' 篇，保留目录结构。';
    });
    root.createEl('h3', { text: 'Obsidian → Kindle' });
    let typedPaths = '';
    const paths = new Setting(root).setName('库内文件夹或文稿路径（多个用 | 分隔）')
      .addText(t=>t.setPlaceholder('书稿/第一章 | 笔记.md').onChange(v=>{typedPaths=v;}));
    action(paths,'核对路径',async()=>{
      const entries=typedPaths.split('|').map(value=>{
        const path=value.trim().replace(/\/+$/,'');
        const file=path && this.app.vault.getAbstractFileByPath(path);
        if (!file || (!file.children && file.extension!=='md')) throw new Error('未找到文件夹或 Markdown 文稿：'+path);
        return file;
      });
      if (!collectNotes(entries).length) throw new Error('所选目录没有 Markdown 文稿。');
      this.close();
      new TransferModal(this.plugin,input,entries).open();
    });
    const initial = this.entries ? collectNotes(this.entries) : active ? [active] : [];
    if (!initial.length) {
      root.createEl('p', { text: '在文件列表右键文件夹或多选笔记，选择「发送到 Kindle」。' });
      return;
    }
    this.filename = initial[0].name;
    root.createEl('p', { text: '在 Kindle 传输页按 I 允许接收。文件将放进「收件箱」，同名异稿另存。' });
    if (!this.entries && active && this.plugin.links.has(active.path)) root.createEl('p', {
      text: '这篇笔记已关联 Kindle 原稿。发回后打开原稿，按 Ctrl+D 对照修改，按 M 逐处合并。'
    });
    const chosen = new Set(initial);
    const outbound = new Setting(root).setName(this.entries ? '已选文件与文件夹（含子目录）' : active.path || active.name);
    const selected = root.createEl('p', { text: '已选 '+chosen.size+' 篇' });
    action(outbound, '发送所选', async () => {
      if (typedPaths.trim()) throw new Error('请先点「核对路径」，确认后再发送。');
      const list = [...chosen];
      if (!list.length) throw new Error('请先选择文稿。');
      const { url, info } = await connect();
      if (!info.receive) throw new Error('请在 Kindle 传输页按 I 允许接收，然后重新发送。');
      if (list.length > info.remaining) throw new Error('本次最多还可新建 ' + info.remaining + ' 篇，请减少选择或重开会话。');
      const sent = [];
      for (const note of list) {
        if (this.closed) return;
        try {
          status.textContent = '正在发送 ' + (sent.length + 1) + ' / ' + list.length;
          const text = await this.app.vault.read(note);
          if (this.closed) return;
          sent.push(await sendNote(url, note.name, text, requestUrl, this.plugin.links.get(note.path), note.stat?.mtime,
            this.entries && info.tree ? note.path.slice(0,-note.name.length) : ''));
        } catch (error) {
          throw new Error('已完成 ' + sent.length + ' 篇，停在 ' + note.name + '。' + error.message);
        }
      }
      status.textContent = '已确认 ' + sent.length + ' 篇 · Kindle 收件箱/' + sent.join('、');
      new Notice(list.some(note => this.plugin.links.has(note.path)) ?
        '已送达。在 Kindle 原稿按 Ctrl+D 对照回传稿。' : '已送达 Kindle 收件箱，按 O 查看');
    });
    if (this.entries) {
      const more=root.createEl('details');
      more.createEl('summary',{text:'核对所选路径'});
      for (const note of initial) more.createEl('p',{text:note.path});
      return;
    }
    if (active.parent && active.parent.children) {
      const siblings = active.parent.children.filter(f => f instanceof TFile && f.extension === 'md');
      if (siblings.length > 1) {
        const more = root.createEl('details');
        more.createEl('summary', { text: '选择同目录的其他笔记（最多 100 篇）' });
        more.addEventListener('toggle', () => {
          if (!more.open || this.listed) return;
          this.listed = true;
          for (const note of siblings) {
            new Setting(more).setName(note.name).addToggle(toggle => toggle.setValue(note === active).onChange(value => {
              if (value && chosen.size >= 100 && !chosen.has(note)) {
                toggle.setValue(false);
                new Notice('每次最多选择 100 篇');
                return;
              }
              if (value) chosen.add(note); else chosen.delete(note);
              selected.textContent = '已选 ' + chosen.size + ' 篇';
            }));
          }
        });
      }
    }
    if (mobile) return;
    action(new Setting(root).setName('仅下载当前笔记，供 USB 复制'), '下载 Markdown', async () => {
      const text = await this.app.vault.read(active);
      const url = URL.createObjectURL(new Blob([text], { type: 'text/markdown;charset=utf-8' }));
      const anchor = document.createElement('a');
      anchor.href = url; anchor.download = active.name;
      document.body.appendChild(anchor); anchor.click(); anchor.remove();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
      this.close();
    });
  }
  onClose() { this.closed = true; this.contentEl.empty(); }
}

async function checkSession(input, request = requestUrl) {
  const url = sessionUrl(input).replace(/document\.md$/, 'status');
  let reply;
  try { reply = await request({ url, method: 'GET', throw: false }); }
  catch (_) {
    throw new Error(Platform.isIosApp
      ? '连接失败。确认同一 Wi-Fi、会话仍开启，并检查 iOS 设置中 Obsidian 的本地网络权限。'
      : '连接失败，请检查 Wi-Fi 和会话地址。');
  }
  if (reply.status === 404) throw new Error('请检查地址并确认 Kindle 已升级到 0.3.1。');
  if (reply.status !== 200) throw new Error('会话不可用，请重新开启。');
  const [encoded, flag, count, duration, stale, batch, quota] = reply.text.split('\n');
  const remaining = Number(quota ?? count), seconds = Number(duration);
  if (!encoded || !/^[01]$/.test(flag) || !Number.isInteger(remaining) || remaining < 0 ||
      remaining > 100 || !Number.isInteger(seconds) || seconds < 1 || seconds > 300)
    throw new Error('会话信息无效，请重新开启。');
  return { stale: stale === "1", batch:Number(batch)||0, tree:quota !== undefined, name: decodeURIComponent(encoded), receive: flag === '1', remaining, seconds };
}

module.exports = class KWriterKeep extends Plugin {
  get mobile() { return Platform.isMobileApp || this.app.isMobile; }
  clearSession() { clearTimeout(this.timer); this.session = ''; this.until = 0; }
  onunload() { this.clearSession(); }
  persistLinks() { return this.saveData({ links: Array.from(this.links) }); }
  async onload() {
    this.links = new Map();
    if (this.loadData) {
      const data = await this.loadData();
      if (Array.isArray(data?.links)) this.links = new Map(data.links);
      const change = (old, next) => {
        let changed = false;
        for (const [path, tag] of [...this.links]) {
          if (path !== old && !path.startsWith(old + '/')) continue;
          changed = true;
          this.links.delete(path);
          if (next) this.links.set(next + path.slice(old.length), tag);
        }
        if (changed) this.persistLinks().catch(() => new Notice('无法更新文稿关联。'));
      };
      this.registerEvent(this.app.vault.on('rename', (file, old) => change(old, file.path)));
      this.registerEvent(this.app.vault.on('delete', file => change(file.path)));
    }
    if (this.app.workspace?.on) {
      const offer = (menu, entries) => {
        if (!entries.some(f=>f.children || f.extension==='md')) return;
        menu.addItem(item=>item.setTitle('发送到 Kindle').setIcon('send')
          .onClick(()=>new TransferModal(this,'',entries).open()));
      };
      this.registerEvent(this.app.workspace.on('file-menu',(menu,file)=>offer(menu,[file])));
      this.registerEvent(this.app.workspace.on('files-menu',(menu,files)=>offer(menu,files)));
    }
    this.addCommand({ id: 'import-kwriter-snapshot', name: '与 Kindle 互传', callback: () => new TransferModal(this).open() });
    if (this.mobile) {
      this.addRibbonIcon('arrow-left-right', '与 Kindle 互传', () => new TransferModal(this).open());
    }
    this.registerObsidianProtocolHandler('kwriter-import', ({ url }) => {
      try { new TransferModal(this, sessionUrl(url || '')).open(); }
      catch (_) { new Notice('请使用 Kindle 当前传输页提供的完整链接。'); }
    });
    this.addCommand({ id: 'export-markdown-for-kwriter', name: this.mobile ? '发送当前笔记到 Kindle' : '发送当前笔记或下载 Markdown', checkCallback: checking => {
      const file = this.app.workspace.getActiveFile();
      if (!(file instanceof TFile) || file.extension !== 'md') return false;
      if (!checking) new TransferModal(this).open();
      return true;
    } });
  }
};
module.exports.testing = { sessionUrl, noteName, importSnapshot, sendNote, checkSession, collectNotes, importBatch };
