// SPDX-License-Identifier: GPL-3.0-or-later
    std::string diffBody;
    bool showingDiff=false,confirmUpdate=false;
    static std::string dateStamp(long long when){
        if(when<=0)return kwriter::tr("时间未知","Unknown time");
        std::time_t stamp=when;
        auto local=std::localtime(&stamp);
        char date[32];
        return local&&std::strftime(date,sizeof date,"%Y-%m-%d %H:%M",local)?date:kwriter::tr("时间未知","Unknown time");
    }
    static long long modifiedAt(const Path& path){
        struct stat st{};
        return lstat(path.c_str(),&st)==0?st.st_mtime:0;
    }
    void tagSnapshot(){
        lan.revision=remember()?state.id+" "+std::to_string(state.digest):"";
    }
    void revisions(){
        if(!preserveCurrent())return;
        checkpoint();
        entries.clear();labels.clear();notice.clear();selected=0;
        shelf=Shelf::Revisions;view=View::Shelf;
        shelfTitle=kwriter::tr("回传稿 · ","Revisions · ")+currentFile().filename().string();
        const auto dir=libraryRoot/"收件箱";
        if(!safeFolder(dir)||state.id.empty()){notice=kwriter::tr("请先从电脑发回这篇文稿","Send this file from the computer first");return;}
        std::error_code ec;
        std::vector<std::pair<long long,Path>> list;
        for(std::filesystem::directory_iterator it(dir,ec),end;!ec&&it!=end;it.increment(ec)){
            const auto path=it->path();
            if(path==currentFile()||path.extension()!=".md"||!regular(path)||!validUtf8(path.filename().string()))continue;
            const auto item=loadState(path);
            if(item.source==state.id)list.emplace_back(item.sent,path);
        }
        std::sort(list.rbegin(),list.rend());
        for(const auto& pair:list){
            const auto item=loadState(pair.second);
            const auto status=item.base==state.digest?kwriter::tr("可对照","Compare"):kwriter::tr("原稿已改","Original changed");
            labels.push_back(std::string(status)+"  "+pair.second.filename().string()+"  "+dateStamp(pair.first));
            entries.push_back(pair.second);
        }
        if(entries.empty())notice=kwriter::tr("没有关联回传稿，普通副本请查看收件箱","No linked revisions. Check Inbox for copies");
    }
    struct Change {
        size_t start,end,otherStart,otherEnd;
        bool take=false;
    };
    std::vector<Change> edits;
    bool merging=false,mergePreview=false;
    size_t editIndex=0;
    std::string mergedBody;
    // Use the same bounded alignment for the overview and interactive review.
    // Coordinates refer to frozen UTF-8 strings and always end on line boundaries.
    static std::vector<Change> alignLines(std::string_view local,std::string_view remote){
        auto pop=[](std::string_view& text){
            auto end=text.find('\n');
            const auto n=end==text.npos?text.size():end+1;
            auto line=text.substr(0,n);text.remove_prefix(n);return line;
        };
        std::vector<Change> result;
        const size_t sizeA=local.size(),sizeB=remote.size();
        while(!local.empty()||!remote.empty()){
            auto a=local,b=remote;
            if(pop(a)==pop(b)){local=a;remote=b;continue;}
            const size_t start=sizeA-local.size(),other=sizeB-remote.size();
            if(result.size()>=511){
                result.push_back({start,sizeA,other,sizeB});
                break;
            }
            std::array<std::string_view,24> left{},right{};
            size_t m=0,n=0;
            a=local;b=remote;
            while(!a.empty()&&m<left.size())left[m++]=pop(a);
            while(!b.empty()&&n<right.size())right[n++]=pop(b);
            size_t remove=m,add=n;
            for(size_t i=0;i<m;++i){
                for(size_t j=0;j<n&&i+j<remove+add;++j){
                    if(left[i]==right[j]){remove=i;add=j;}
                }
            }
            // Pair adjacent changed paragraphs individually. Insertions and
            // deletions have an empty span on the opposite side.
            for(size_t i=0;i<std::max(remove,add);++i){
                const size_t x=sizeA-local.size(),y=sizeB-remote.size();
                if(i<remove)pop(local);
                if(i<add)pop(remote);
                if(result.size()>=511){
                    result.push_back({x,sizeA,y,sizeB});return result;
                }
                result.push_back({x,sizeA-local.size(),y,sizeB-remote.size()});
            }
        }
        return result;
    }
    static std::string describeChange(const Change& edit,std::string_view a,std::string_view b,bool brief){
        auto excerpt=[brief](std::string_view part){
            if(part.empty())return std::string(kwriter::tr("（无）","(none)"));
            if(part=="\n")return std::string(kwriter::tr("（空行）","(blank line)"));
            if(brief&&part.size()>4096){
                size_t n=4096;
                while((static_cast<unsigned char>(part[n])&0xc0)==0x80)--n;
                return std::string(part.substr(0,n))+kwriter::tr("… 已截取","… truncated");
            }
            if(part.back()=='\n')part.remove_suffix(1);
            else return std::string(part)+kwriter::tr("（末尾无换行）"," (no final newline)");
            return std::string(part);
        };
        return "− "+excerpt(a.substr(edit.start,edit.end-edit.start))+
            "\n+ "+excerpt(b.substr(edit.otherStart,edit.otherEnd-edit.otherStart))+"\n";
    }
    static std::string changes(std::string_view a,std::string_view b){
        auto ranges=alignLines(a,b);
        if(ranges.empty())return kwriter::tr("两份正文完全相同","Texts are identical");
        std::string out=kwriter::tr("− 当前稿   + 对照稿\n","− Current   + Revision\n");
        size_t cursor=0,line=1;
        for(const auto& edit:ranges){
            if(out.size()>24576){out+=kwriter::tr("\n其余差异已省略，按 V 查看全文","\nMore changes hidden. V for full text");break;}
            line+=std::count(a.begin()+cursor,a.begin()+edit.start,'\n');cursor=edit.start;
            out+=kwriter::tr("\n本机第 ","\nLine ")+std::to_string(line)+kwriter::tr(" 行\n"," \n")+describeChange(edit,a,b,true);
        }
        return out;
    }
    size_t chosenCount()const{
        return std::count_if(edits.begin(),edits.end(),[](const Change& e){return e.take;});
    }
    bool assemble(){
        mergedBody.clear();
        size_t pos=0;
        for(const auto& e:edits)if(e.take){
            mergedBody.append(doc.text(),pos,e.start-pos);
            mergedBody.append(previewText,e.otherStart,e.otherEnd-e.otherStart);
            pos=e.end;
        }
        mergedBody.append(doc.text(),pos);
        return mergedBody.size()<=1024*1024;
    }
    void renderMerge(){
        const auto& edit=edits[editIndex];
        if(mergePreview){
            if(assemble())diffBody=mergedBody;
            else{mergePreview=false;diffBody=kwriter::tr("合稿超过 1 MiB，请减少选择","Over 1 MiB. Select fewer changes");}
        }else{
            const auto& local=doc.text();
            const auto line=1+std::count(local.begin(),local.begin()+edit.start,'\n');
            diffBody=kwriter::tr("本机第 ","Line ")+std::to_string(line)+kwriter::tr(" 行   已选 ","   Selected ")+std::to_string(chosenCount())+kwriter::tr(" 处\n"," changes\n")+
                (edit.take?kwriter::tr("采用回传稿（+）","Take revision (+)"):kwriter::tr("保留本机（−）","Keep current (−)"))+"\n\n"+
                describeChange(edit,local,previewText,false);
        }
        showingDiff=true;showReading(true);
    }
    void mergeKey(const kw::KeyEvent& e){
        const auto& key=e.key;
        if(key=="Escape"){
            if(mergePreview){mergePreview=false;renderMerge();}
            else{merging=false;view=View::Shelf;previewPath.clear();edits.clear();}
        }else if(key=="v"&&!e.repeat){
            mergePreview=!mergePreview;renderMerge();
        }else if(!mergePreview&&(key=="Left"||key=="Right")){
            if(key=="Left"&&editIndex) --editIndex;
            if(key=="Right"&&editIndex+1<edits.size())++editIndex;
            renderMerge();
        }else if(!mergePreview&&(key==" "||key=="Space")&&!e.repeat){
            edits[editIndex].take=!edits[editIndex].take;renderMerge();
        }else if(key=="r"&&!e.repeat){
            if(!chosenCount()||!assemble()){
                mergePreview=false;diffBody=chosenCount()?kwriter::tr("合稿超过 1 MiB，请减少选择","Over 1 MiB. Select fewer changes"):kwriter::tr("未选修改，按空格采用当前一处","Space to accept this change");
                showReading(true);
            }else{
                mergePreview=true;renderMerge();confirmUpdate=true;
            }
        }else{panelEvent(e);return;}
        paint();
    }
    void compareRevision(const Path& file){
        const auto item=loadState(file);
        if(!regular(file)||!safeFolder(file.parent_path())||item.source.empty()||item.source!=state.id){
            notice=kwriter::tr("关联已变化，请重新打开","Link changed. Reopen");return;
        }
        try{
            DocumentStore incoming(file.string());
            if(incoming.pendingRecovery()){notice=kwriter::tr("回传稿有待恢复内容，请先处理","Recover the incoming draft first");return;}
            previewText=incoming.original();
            if(previewText==doc.text()){notice=kwriter::tr("两份正文完全相同，无需更新","Already identical");return;}
            previewPath=file;
            diffBody=kwriter::tr("原稿 ","Original ")+currentFile().filename().string()+"\n"+std::string(item.base==fingerprint(doc.text())?kwriter::tr("取稿后本机未改","Original unchanged"):kwriter::tr("注意：取稿后本机也有改动","Local edits since transfer"))+
                kwriter::tr("\n本机 ","\nKindle ")+dateStamp(modifiedAt(currentFile()))+kwriter::tr("\n电脑 ","\nComputer ")+dateStamp(item.sent)+
                "\n"+file.filename().string()+"\n"+changes(doc.text(),previewText);
            merging=false;showingDiff=true;confirmUpdate=false;showReading(true);
        }catch(const std::exception&){notice=kwriter::tr("回传稿不可读","Cannot read revision");}
    }
    void reviewKey(const kw::KeyEvent& e){
        const auto& key=e.key;
        if(e.ctrl||e.alt)return;
        if(confirmUpdate){
            if(key=="Escape"){confirmUpdate=false;paint();}
            else if(key=="y"&&!e.repeat){
                confirmUpdate=false;
                try{
                    DocumentStore next(previewPath.string());
                    if(!regular(previewPath)||!safeFolder(previewPath.parent_path())||
                       next.original()!=previewText||next.pendingRecovery()||loadState(previewPath).source!=state.id){
                        throw std::runtime_error("revision changed");
                    }
                    if(merging)previewText=std::move(mergedBody);
                    restorePreview();
                }catch(const std::exception&){view=View::Shelf;notice=kwriter::tr("回传稿已变化，请重新对照","Revision changed. Compare again");}
                merging=false;edits.clear();previewPath.clear();paint();
            }
            return;
        }
        if(merging){mergeKey(e);return;}
        if(key=="m"&&shelf==Shelf::Revisions&&!e.repeat){
            edits=alignLines(doc.text(),previewText);
            if(edits.empty())return;
            editIndex=0;merging=true;mergePreview=false;renderMerge();paint();return;
        }
        if(key=="Escape"){view=View::Shelf;previewPath.clear();paint();}
        else if(key=="r"&&!e.repeat){
            if(shelf==Shelf::Revisions)confirmUpdate=true;
            else{restorePreview();previewPath.clear();}
            paint();
        }else if(key=="v"&&!e.repeat){
            if(shelf==Shelf::Versions&&!showingDiff)diffBody=changes(doc.text(),previewText);
            showingDiff=!showingDiff;showReading(true);paint();
        }else panelEvent(e);
    }

    struct Bookmark {size_t pos;std::string context;size_t offset;};
    std::vector<Bookmark> marks;
    Path marksPath()const{return libraryRoot/".versions"/state.id/"bookmarks";}
    void loadMarks(){
        marks.clear();
        if(state.id.empty()||!safeFolder(marksPath().parent_path())||!regular(marksPath()))return;
        std::ifstream in(marksPath());
        Bookmark mark{};
        size_t n=0;
        while(marks.size()<128&&in>>mark.pos>>mark.offset>>n&&n&&n<=128&&mark.offset<=n&&in.get()=='\n'){
            mark.context.resize(n);
            if(!in.read(mark.context.data(),n)||!validUtf8(mark.context))break;
            marks.push_back(mark);
        }
    }
    bool saveMarks(){
        std::ostringstream out;
        for(const auto& mark:marks)
            out<<mark.pos<<' '<<mark.offset<<' '<<mark.context.size()<<'\n'<<mark.context<<'\n';
        std::string error;
        return safeFolder(marksPath().parent_path())&&atomicFile(marksPath().string(),out.str(),error);
    }
    size_t locate(const Bookmark& mark)const{
        const auto& text=doc.text();
        size_t best=text.npos,distance=text.npos;
        for(size_t at=text.find(mark.context);at!=text.npos;at=text.find(mark.context,at+1)){
            const size_t pos=at+mark.offset,d=pos>mark.pos?pos-mark.pos:mark.pos-pos;
            if(d<distance){best=pos;distance=d;}
            if(pos>=mark.pos)break;
        }
        return best;
    }
    void bookmarks(bool add){
        if(!preserveCurrent())return;
        if(!remember()){flashStatus(kwriter::tr("请先保存文稿","Save first"));return;}
        loadMarks();
        if(add){
            if(doc.text().empty()||marks.size()>=128){flashStatus(kwriter::tr("正文为空或书签已满","Empty text or bookmarks full"));return;}
            const auto pos=doc.caret();
            for(const auto& mark:marks)if(locate(mark)==pos){flashStatus(kwriter::tr("此处已有书签","Already bookmarked"));return;}
            size_t start=pos>24?pos-24:0,end=std::min(doc.text().size(),pos+72);
            auto middle=[&](size_t i){return i<doc.text().size()&&(static_cast<unsigned char>(doc.text()[i])&0xc0)==0x80;};
            while(middle(start))++start;
            while(middle(end))--end;
            marks.push_back({pos,doc.text().substr(start,end-start),pos-start});
            flashStatus(saveMarks()?kwriter::tr("已加书签","Bookmark added"):kwriter::tr("书签保存失败","Cannot save bookmark"));return;
        }
        shelf=Shelf::Bookmarks;view=View::Shelf;selected=0;notice.clear();
        shelfTitle=kwriter::tr("文稿书签","Bookmarks");labels.clear();
        for(const auto& mark:marks){
            auto label=mark.context;
            for(auto& c:label)if(c=='\n'||c=='\r'||c=='\t')c=' ';
            labels.push_back((locate(mark)==doc.text().npos?kwriter::tr("约  ","Near  "):"")+label);
        }
    }
