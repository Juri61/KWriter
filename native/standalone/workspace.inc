// SPDX-License-Identifier: GPL-3.0-or-later
// App workspace commands. Only explicit actions enumerate the entire library.
    using Path=std::filesystem::path;
    enum class Shelf { Tools, Trash, Recent, Results, Versions, Chapters, Revisions, Bookmarks };
    Shelf shelf=Shelf::Tools;
    std::vector<Path> entries;
    std::vector<std::string> labels;
    std::string shelfTitle,previewText;
    Path previewPath;
    bool snapshotDue=false;
    Clock::time_point lastSnapshot=Clock::now();
    int rememberedPage=0;
    struct State {
        std::string id;
        size_t caret=0;
        int scroll=0,page=0;
        uint64_t digest=0;
        long long opened=0;
        int progress=0;
        std::string source;
        uint64_t base=0;
        long long sent=0;
    } state;
    static Path metadata(const Path& file){
        return file.parent_path()/("."+file.filename().string()+".native-state");
    }
    static bool regular(const Path& file){
        std::error_code ec;
        return std::filesystem::is_regular_file(std::filesystem::symlink_status(file,ec));
    }
    static State loadState(const Path& file){
        auto path=metadata(file);
        if(!regular(path))return {};
        State v;
        std::ifstream in(path);
        in.width(16);
        if(!(in>>v.id>>v.caret>>v.scroll>>v.page>>v.digest>>v.opened>>v.progress)
            ||v.id.size()!=7||v.id[0]!='v'||v.progress<0||v.progress>2)return {};
        for(unsigned char c:v.id)if(!std::isalnum(c))return {};
        in.width(16);
        if(!(in>>v.source>>v.base>>v.sent)||v.source.size()!=7)v.source.clear();
        return v;
    }
    static uint64_t fingerprint(const std::string& text){
        uint64_t hash=14695981039346656037ULL;
        for(unsigned char c:text)hash=(hash^c)*1099511628211ULL;
        return hash;
    }
    bool writeState(const Path& file,State& v){
        if(!regular(file)||!safeFolder(file.parent_path()))return false;
        if(v.id.empty()){
            const auto root=libraryRoot/".versions";
            std::error_code ec;
            std::filesystem::create_directory(root,ec);
            if(!safeFolder(root))return false;
            auto pattern=(root/"vXXXXXX").string();
            if(!mkdtemp(pattern.data()))return false;
            v.id=Path(pattern).filename().string();
        }
        std::ostringstream out;
        out<<v.id<<' '<<v.caret<<' '<<v.scroll<<' '<<v.page<<' '<<v.digest<<' '<<v.opened<<' '<<v.progress<<" "<<(v.source.empty()?"-":v.source)<<" "<<v.base<<" "<<v.sent<<'\n';
        std::string error;
        const auto path=metadata(file);
        if(regular(path)){
            std::ifstream input(path);
            std::string old;
            if(std::getline(input,old)&&old+"\n"==out.str())return true;
        }
        return atomicFile(path.string(),out.str(),error);
    }
    Path currentFile()const{return std::filesystem::absolute(o.file).lexically_normal();}
    void resumePosition(){
        state=loadState(currentFile());
        rememberedPage=0;
        if(state.digest==fingerprint(doc.text())){
            doc.setCaret(state.caret);
            scrollOrigin=std::max(0,state.scroll);
            rememberedPage=std::max(0,state.page);
        }
        state.opened=std::time(nullptr);
        snapshotDue=false;
        lastSnapshot=Clock::now();
    }
    bool remember(){
        if(documentTrashed||!regular(currentFile()))return false;
        if(!state.opened)state.opened=std::time(nullptr);
        state.caret=doc.caret();state.scroll=scrollOrigin;state.page=rememberedPage;
        state.digest=fingerprint(doc.text());
        return writeState(currentFile(),state);
    }
    std::vector<Path> versions(const std::string& id)const{
        std::vector<Path> result;
        if(id.empty())return result;
        auto folder=libraryRoot/".versions"/id;
        if(!safeFolder(folder))return result;
        std::error_code ec;
        for(std::filesystem::directory_iterator it(folder,ec),end;!ec&&it!=end;it.increment(ec)){
            const auto& path=it->path();
            if(regular(path)&&path.extension()==".md"&&validUtf8(path.filename().string()))result.push_back(path);
        }
        std::sort(result.rbegin(),result.rend());
        return result;
    }
    std::vector<Path> versions()const{return versions(state.id);}
    bool snapshot(bool manual){
        if(!remember())return false;
        auto root=libraryRoot/".versions"/state.id;
        if(!safeFolder(root))return false;
        auto previous=versions();
        if(!manual&&!previous.empty()){
            try{
                if(DocumentStore(previous.front().string()).original()==doc.text()){
                    snapshotDue=false;lastSnapshot=Clock::now();return true;
                }
            }catch(const std::exception&){return false;}
        }
        const auto now=std::time(nullptr);
        char date[40];
        if(!std::strftime(date,sizeof date,"%Y-%m-%d %H-%M-%S",std::localtime(&now)))return false;
        std::string error;
        for(int i=0;i<100;++i){
            auto file=root/(std::string(date)+"-"+std::to_string(100+i)+(manual?" 重要.md":" 自动.md"));
            auto other=root/(std::string(date)+"-"+std::to_string(100+i)+(manual?" 自动.md":" 重要.md"));
            if(regular(other)||regular(file))continue;
            if(!createFileExclusive(file.string(),doc.text(),error))return false;
            int retained=manual?0:1;
            for(const auto& old:previous){
                if(old.stem().string().find(" 自动")!=std::string::npos&&++retained>20){
                    std::error_code ec;std::filesystem::remove(old,ec);
                }
            }
            snapshotDue=false;lastSnapshot=Clock::now();return true;
        }
        return false;
    }
    void checkpoint(){
        if(documentTrashed||modified)return;
        if(snapshotDue){
            if(!snapshot(false))flashStatus(kwriter::tr("正文已保存，未能创建历史版本","Text saved. History unavailable"));
        }else if(state.opened)remember();
    }
#include "review.inc"
    void showVersions(){
        if(!preserveCurrent())return;
        checkpoint();
        entries=versions();labels.clear();
        for(const auto& file:entries)labels.push_back(file.stem().string());
        shelfTitle=kwriter::tr("历史版本","History");shelf=Shelf::Versions;selected=0;view=View::Shelf;notice.clear();
    }
    void restorePreview(){
        if(!snapshot(true)){flashStatus(kwriter::tr("备份失败，已取消恢复","Backup failed. Restore canceled"));view=View::Editor;return;}
        if(!store.save(previewText)){flashStatus(kwriter::tr("恢复失败，原稿已保留","Restore failed. Original kept"));view=View::Editor;return;}
        doc.setText(previewText);doc.setCaret(doc.text().size());selection.reset();counts.reset();
        savedCounts=countWriting(doc.text());rememberedPage=scrollOrigin=0;
        snapshotDue=true;updateLayout();view=View::Editor;flashStatus(kwriter::tr("已恢复，原稿留在重要版本中","Restored. Original saved as a version"));
    }
    void browse(Shelf kind,const std::string& query={}){
        entries.clear();labels.clear();selected=0;shelf=kind;view=View::Shelf;notice.clear();
        const bool trash=kind==Shelf::Trash,recent=kind==Shelf::Recent;
        shelfTitle=trash?kwriter::tr("废纸篓","Trash"):recent?kwriter::tr("最近打开","Recent"):kwriter::tr("搜索结果","Search results");
        const auto root=trash?libraryRoot/".trash":libraryRoot;
        if(!safeFolder(root))return;
        std::error_code ec;
        std::vector<std::pair<long long,Path>> matches;
        for(std::filesystem::recursive_directory_iterator it(root,std::filesystem::directory_options::skip_permission_denied,ec),end;
            !ec&&it!=end;it.increment(ec)){
            const auto& path=it->path();
            auto name=path.filename().string();
            if(name.empty()||name[0]=='.'||!validUtf8(name)){it.disable_recursion_pending();continue;}
            if(trash&&folder(path)&&path.parent_path().parent_path()==root){
                matches.emplace_back(0,path);it.disable_recursion_pending();continue;
            }
            if(!regular(path)||(path.extension()!=".md"&&path.extension()!=".txt"))continue;
            auto stamp=recent?loadState(path).opened:0;
            if(recent&&!stamp)continue;
            if(!query.empty()&&name.find(query)==std::string::npos){
                try{if(DocumentStore(path.string()).original().find(query)==std::string::npos)continue;}
                catch(const std::exception&){continue;}
            }
            matches.emplace_back(-stamp,path);
        }
        std::sort(matches.begin(),matches.end());
        for(const auto& item:matches){
            entries.push_back(item.second);
            labels.push_back(trash?item.second.filename().string()+(folder(item.second)?"  /":""):item.second.lexically_relative(root).string());
            if(recent&&entries.size()==30)break;
        }
        if(ec)notice=kwriter::tr("部分目录无法读取","Some folders unavailable");
    }
    void restoreTrash(const Path& path){
        Path dest=libraryRoot;
        const auto origin=path.parent_path()/".origin";
        std::string relative;
        if(regular(origin)&&std::getline(std::ifstream(origin),relative)){
            Path candidate=(libraryRoot/relative).lexically_normal();
            if(!relative.empty()&&relative.front()!='.'&&safeFolder(candidate))dest=candidate;
        }
        if(!safeFolder(path.parent_path())){notice=kwriter::tr("无法访问废纸篓","Trash unavailable");return;}
        Path target=dest/path.filename();
        std::string error;
        for(int i=2;reservedName(target)&&i<=1000;++i){
            auto suffix=" ("+std::to_string(i)+")"+path.extension().string();
            auto stem=path.stem().string();
            while(stem.size()+suffix.size()>160){
                stem.pop_back();
                while(!stem.empty()&&!validUtf8(stem))stem.pop_back();
            }
            target=dest/(stem+suffix);
        }
        if(!(folder(path)?moveFolder:moveDocument)(path.string(),target.string(),error)){notice=error;return;}
        std::error_code ec;
        std::filesystem::remove(origin,ec);std::filesystem::remove(path.parent_path(),ec);
        libraryFolder=dest;showLibrary();
        const auto restored=std::find(files.begin(),files.end(),target);
        if(restored!=files.end())selected=int(restored-files.begin());
        notice=(target.filename()==path.filename()?kwriter::tr("已恢复 ","Restored "):kwriter::tr("同名，已另存 ","Name in use. Saved as "))+target.filename().string();
    }
    static bool reservedName(const Path& file){
        struct stat st{};
        auto exists=[&](const Path& p){return lstat(p.c_str(),&st)==0||errno!=ENOENT;};
        const auto prefix=(file.parent_path()/("."+file.filename().string())).string();
        return exists(file)||exists(prefix+".native-state")||exists(prefix+".native-backup")||exists(prefix+".native-recovery");
    }
    std::vector<Path> chapterFiles()const{
        std::vector<Path> result;
        const auto dir=documentDirectory();
        if(!safeFolder(dir))return result;
        std::error_code ec;
        std::map<std::string,Path> remaining;
        for(std::filesystem::directory_iterator it(dir,ec),end;!ec&&it!=end;it.increment(ec)){
            const auto& path=it->path();
            const auto name=path.filename().string();
            if(name[0]!='.'&&name.find('\n')==std::string::npos&&validUtf8(name)&&regular(path)&&
               (path.extension()==".md"||path.extension()==".txt"))remaining.emplace(name,path);
        }
        auto order=dir/".chapters";
        if(regular(order)){
            std::ifstream in(order);
            std::string name;
            while(std::getline(in,name)){
                auto found=remaining.find(name);
                if(found!=remaining.end()){result.push_back(found->second);remaining.erase(found);}
            }
        }
        for(const auto& pair:remaining)result.push_back(pair.second);
        return result;
    }
    bool saveOrder(const std::vector<Path>& list){
        std::string order,error;
        for(const auto& file:list)order+=file.filename().string()+"\n";
        return atomicFile((documentDirectory()/".chapters").string(),order,error);
    }
    void chapters(Path focus={}){
        entries=chapterFiles();labels.clear();selected=0;notice.clear();
        size_t words=0;
        const char* stages[]={kwriter::tr("初稿","Draft"),kwriter::tr("修订","Review"),kwriter::tr("定稿","Final")};
        for(const auto& path:entries){
            if(path==focus)selected=int(labels.size());
            try{
                auto n=amount(countWriting(DocumentStore(path.string()).original()));
                words+=n;
                labels.push_back(std::string(stages[loadState(path).progress])+"  "+std::to_string(n)+" "+unit()+"   "+path.filename().string());
            }catch(const std::exception&){labels.push_back(kwriter::tr("无法读取  ","Cannot read  ")+path.filename().string());}
        }
        shelfTitle=documentDirectory().filename().string()+"   "+std::to_string(entries.size())+kwriter::tr(" 章   "," chapters   ")+std::to_string(words)+" "+unit();
        shelf=Shelf::Chapters;view=View::Shelf;
    }
    void adjacent(int delta){
        if(!preserveCurrent())return;
        libraryFolder=currentFile().parent_path();
        auto list=chapterFiles();
        auto found=std::find(list.begin(),list.end(),currentFile());
        if(found==list.end())return;
        auto i=found-list.begin()+delta;
        if(i<0||size_t(i)>=list.size()){flashStatus(kwriter::tr("没有相邻章节","No adjacent chapter"));return;}
        openDocument(list[size_t(i)]);
    }
    void chapterAction(const std::string& key,Path file){
        if(key=="p"){
            auto v=loadState(file);v.progress=(v.progress+1)%3;
            if(!writeState(file,v)){notice=kwriter::tr("无法保存进度","Cannot save progress");return;}
            if(currentFile()==file)state.progress=v.progress;
        }else if(key=="e"||key=="m"){
            if(key=="m"&&size_t(selected+1)>=entries.size()){notice=kwriter::tr("请选择有下一章的文稿","Pick a file with a next chapter");return;}
            std::string body,error;
            const size_t first=key=="m"?size_t(selected):0,last=key=="m"?first+2:entries.size();
            for(size_t i=first;i<last;++i){
                try{
                    DocumentStore part(entries[i].string());
                    if(!regular(entries[i])||part.pendingRecovery()){notice=kwriter::tr("请先检查原稿和未恢复的草稿","Check originals and pending drafts");return;}
                    if(i!=first)body+="\n\n";
                    body+=part.original();
                    if(body.size()>1024*1024){notice=kwriter::tr("合稿超过 1 MiB，已取消","Merged file exceeds 1 MiB");return;}
                }catch(const std::exception&){notice=kwriter::tr("章节读取失败，已取消","Cannot read chapter");return;}
            }
            const auto dest=documentDirectory()/"合稿";
            std::error_code ec;std::filesystem::create_directory(dest,ec);
            if(!safeFolder(dest)){notice=kwriter::tr("无法打开合稿目录","Cannot open merge folder");return;}
            for(int i=1;i<=999;++i){
                auto target=dest/((key=="m"?"并章-":"全稿-")+std::to_string(i)+".md");
                if(reservedName(target))continue;
                notice=createFileExclusive(target.string(),body,error)?kwriter::tr("已生成 合稿/","Created in 合稿/")+target.filename().string():kwriter::tr("合稿保存失败","Cannot save merged file");
                return;
            }
            notice=kwriter::tr("合稿目录已满","Merge folder full");return;
        }else{
            int next=selected+(key=="Left"?-1:1);
            if(next<0||next>=int(entries.size()))return;
            std::swap(entries[size_t(selected)],entries[size_t(next)]);
            if(!saveOrder(entries)){std::swap(entries[size_t(selected)],entries[size_t(next)]);notice=kwriter::tr("排序保存失败","Could not save order");return;}
        }
        chapters(file);
    }
    void splitChapter(const Path& path){
        const auto pos=doc.caret();
        if(!pos||pos==doc.text().size()){notice=kwriter::tr("请在正文中间分章","Place cursor inside the text");return;}
        if(!snapshot(true)){notice=kwriter::tr("备份失败，已取消","Backup failed. Canceled");return;}
        auto order=chapterFiles();
        std::string error;
        if(!createFileExclusive(path.string(),doc.text().substr(pos),error)){notice=kwriter::tr("无法新建，请检查文件名","Cannot create file. Check name");return;}
        if(!store.save(doc.text().substr(0,pos))){notice=kwriter::tr("原稿未改动，后半部分已另存","Original unchanged. End saved separately");return;}
        auto it=std::find(order.begin(),order.end(),currentFile());
        order.insert(it==order.end()?it:it+1,path);
        const bool ordered=saveOrder(order);
        doc.setText(store.original());counts.reset();selection.reset();updateLayout();
        savedCounts=countWriting(doc.text());snapshotDue=true;
        openDocument(path);
        if(!ordered)flashStatus(kwriter::tr("已分章，排序保存失败","Chapter split. Order not saved"));
    }
    void shelfKey(const kw::KeyEvent& e){
        const auto& key=e.key;
        if(key=="Escape"){if(shelf==Shelf::Versions||shelf==Shelf::Bookmarks||shelf==Shelf::Revisions)view=View::Editor;else showLibrary();return;}
        if(labels.empty())return;
        int step=key=="Up"?-1:key=="Down"?1:key=="PageUp"?-shelfCapacity():key=="PageDown"?shelfCapacity():0;
        if(step){
            int n=int(labels.size());
            selected=std::abs(step)==1?(selected+step+n)%n:std::clamp(selected+step,0,n-1);
            notice.clear();return;
        }
        if(e.repeat||selected<0||size_t(selected)>=labels.size())return;
        if(shelf==Shelf::Tools){
            if(key!="Enter")return;
            if(selected==0)chapters(managedFile);
            else if(selected==1)browse(Shelf::Recent);
            else if(selected==2)browse(Shelf::Trash);
            else if(selected==4){
                trashBack=View::Shelf;view=View::TrashDocument;notice.clear();
            }
            else{
                view=View::Library;beginNew();view=selected==3?View::Query:View::Rename;
                if(view==View::Rename){field.setText(folder(managedFile)?managedFile.filename().string():managedFile.stem().string());field.setCaret(field.text().size());}
            }
            return;
        }
        if(shelf==Shelf::Bookmarks){
            if(key=="Delete"){
                marks.erase(marks.begin()+selected);
                if(saveMarks())bookmarks(false);
                else{loadMarks();notice=kwriter::tr("删除失败","Delete failed");}
            }else if(key=="Enter"){
                const auto& mark=marks[size_t(selected)];
                const auto pos=locate(mark);
                doc.setCaret(pos==doc.text().npos?mark.pos:pos);
                selection.reset();view=View::Editor;
                if(pos==doc.text().npos)flashStatus(kwriter::tr("上下文已改，跳至原位置附近","Context changed. Near old position"));
            }
            return;
        }
        auto path=entries[size_t(selected)];
        if(shelf==Shelf::Revisions){if(key=="Enter")compareRevision(path);return;}
        if(shelf==Shelf::Chapters&&(key=="Left"||key=="Right"||key=="p"||key=="m"||key=="e")){
            chapterAction(key,path);return;
        }
        if(key!="Enter")return;
        if(shelf==Shelf::Trash){restoreTrash(path);return;}
        if(shelf==Shelf::Versions){
            try{
                if(!regular(path)||!safeFolder(path.parent_path())){notice=kwriter::tr("版本不存在","Version missing");return;}
                showingDiff=false;confirmUpdate=false;previewText=DocumentStore(path.string()).original();previewPath=path;showReading(true);
            }catch(const std::exception&){notice=kwriter::tr("版本读取失败","Cannot read version");}
            return;
        }
        if(!regular(path)||!safeFolder(path.parent_path())){notice=kwriter::tr("文稿不存在","File missing");return;}
        libraryFolder=path.parent_path();openDocument(path);
    }
