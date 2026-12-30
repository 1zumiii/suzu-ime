// 离线同步的核心（ime-303）：读写本机的同步目录，解密、合并别的设备的包，本机有新改动时写出自己的包。
// 不联网，也不知道文件怎么到别的设备，那是搬运模块的事（sync/remote/）。两者的配合见 folder_protocol.h。
//
// 目录（默认 <用户目录>/suzu_sync/offline/，安卓在 noBackupFilesDir 下）：
//   state.tsv   同步码、槽位、见过的包和合并到哪里了，权限 0600
//   in/ out/    见 folder_protocol.h。里面都是密文，词频等明文只在内存里
//
// 只有本机自己的新改动才重写并上传，合并别的设备的内容不触发：每次取出并入前的内容，与上次结束时的摘要（base）比较，
// 不同就是有新改动。并入、取出在一把锁里做完，之后新打的词留到下一轮。
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "sync/folder_protocol.h"
#include "sync/folder_state.h"
#include "sync/session_gate.h"

namespace suzu::input::sync {

// 本机词库由各端提供。小黑屋、最近用词和候选映射直接读写用户目录里的文件
class FolderHost {
public:
    virtual ~FolderHost() = default;
    // 一把锁里取出并入前的快照、并入 remote（可为空）、取出并入后的快照和时刻。各输出可为空
    virtual bool exchange_words(const std::string * remote, std::string * before, std::string * after, uint64_t * tick, std::string * err) = 0;
    // 改小黑屋词表时与删词、置顶共用文件锁。write 返回 true 时要刷新已加载的词表
    virtual void with_cold_file(const std::function<bool()> & write) { (void)write(); }
};

struct FolderDevice {
    std::string id, name, platform;
};

class FolderSync {
public:
    using Emit = std::function<void(const std::string & event, const std::string & json)>;
    enum class Status {
        Ok,
        Busy,       // 正在同步，稍后再试
        Invalid,    // 同步码不对，或已经更换
        NotJoined,  // 还没有开启
        Already,    // 已经开启
        Moved,      // 同步码已在别的设备上更换，要重新加入
        Failed,     // 读写不了本机的记录
    };

    // private_dir 为空时用默认位置。gate 与蓝牙同步共用。host 与 gate 的生命周期要长于本对象
    FolderSync(std::string user_dir, std::string private_dir, FolderDevice me, FolderHost & host, std::shared_ptr<SessionGate> gate, Emit emit);
    ~FolderSync();
    FolderSync(const FolderSync &) = delete;
    FolderSync & operator=(const FolderSync &) = delete;

    Status create();                             // 第一台设备：生成同步码
    Status join(const std::string & code);       // 用别的设备的同步码加入。已在别的空间时换过去
    Status leave();                              // 退出并删掉本机的同步码和记录，词库不受影响
    std::string code();                          // 同步码，只在用户主动查看、复制时调用。没有开启时为空
    // {"userdb":bool,"cold":bool,"recent":bool,"mapping":bool}，只改给出的项
    Status set_parts(const std::string & json);
    // 不含同步码。字段见 suzu_core.h 的 suzu_sync_offline_status_json
    std::string status_json();

    Status begin(const Task & task, Plan * out);
    // 在当前线程做完一步
    Step advance(uint64_t run, const Report & report);
    // 立即返回，结果经事件 offline_step 给出。返回 Busy 时没有开始
    Status start_advance(uint64_t run, const Report & report);
    // 搬运模块没做完时报告原因（remote::Error 的名字）
    void end(uint64_t run, const std::string & error);

    // 只供测试：在写状态、写包等落盘之前调用，返回 false 当作进程在这里中断
    std::function<bool(const char * step)> before_write;

private:
    struct Stop { std::string why; };            // 写不进本机时中止这一步
    using Contents = std::array<std::string, kParts>;

    Step advance_held(uint64_t run, const Report & report);
    void step(const Report & report, Step * out);
    // folder_merge.cpp
    bool check_own(const Report & report, Step * out);
    void merge_space(Space & space, const Report & report, Step * out);
    void merge_file(Space & space, const std::string & slot, const Report & report, Step * out);
    bool exchange(int part, const std::string * remote, std::string * after, std::string * err);
    bool take(Contents * out, std::string * err);
    void write_bundle(Space & space, const Contents & contents);
    void new_slot();
    // folder_tasks.cpp
    void rotate(const Report & report, Step * out);
    void finish_rotation();
    void leave_marks(Step * out);
    void clean_old(const Report & report, Step * out);
    void remove_device(const Report & report, Step * out);
    bool settled(const SlotRecord & r, bool all_parts) const;
    bool uncarried(const Space & space) const;

    folder::fs::path in(const std::string & name) const { return dir_ / "in" / name; }
    folder::fs::path out(const std::string & name) const { return dir_ / "out" / name; }
    bool same(const std::string & name) const;   // 远端的与要传的是同一份
    void put(const folder::fs::path & p, const std::string & data);
    void save();
    void publish();
    void enter(Space space);

    const std::string user_dir_;
    const folder::fs::path dir_;
    const FolderDevice me_;
    FolderHost & host_;
    const std::shared_ptr<SessionGate> gate_;
    const Emit emit_;

    std::mutex op_mu_;                           // 下面的状态。一步做到一半时别的操作返回 Busy
    FolderState s_;
    std::atomic<bool> broken_{false};            // 记录读不出来
    uint64_t run_ = 0;
    Task task_;
    bool wrote_ = false, wrote_next_ = false;    // 这次任务里已经写过包
    uint64_t words_tick_ = 0;
    std::map<std::string, std::string> bad_;     // 读不了的文件与它的哈希，内容没变就不再试

    std::mutex view_mu_;
    FolderState view_;                           // 供 status_json 读，不用等正在做的一步
    bool busy_ = false;

    std::mutex workers_mu_;
    std::condition_variable workers_cv_;
    int workers_ = 0;
};

}  // namespace suzu::input::sync
