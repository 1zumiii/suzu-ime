// 守护进程的命令行参数。改版 Trime 的启动脚本按这些参数拉起它，参数名不能改。
#pragma once

#include <string>
#include <vector>

namespace suzu::daemon {

struct Options {
    bool supervise = false;
    bool child = false;
    int port = 17920;
    std::string model;
    std::string student_vocab;        // 为空时按模型文件名找同名词表（suzu.gguf → suzu.vocab.txt）
    // 组合推理：model_b 与 vocab_b 都给时按 weight_a（A 的权重，0~1）组合两个模型的打分；不给时与单模型相同
    std::string model_b;
    std::string vocab_b;
    double weight_a = 1.0;
    int fusion_schedule = 1;          // 0~2，含义见 EngineConfig::fusion_schedule
    std::string refiner;              // 组合之上的精排权重；空 = 不用，只在组合推理时有效
    double refine_weight = -1;        // 精排占多少（0~1）；负数 = 用默认值
    std::string rime_dir;             // 状态文件、令牌文件所在目录（Trime 的 rime 用户目录）
    std::string log_dir = "/data/local/tmp/suzu_ai";
    int threads = 0;                  // 0 = 按设备 CPU 拓扑自动选择；> 0 时手动覆盖
    int gen_beam = 0;                 // 候选生成每层最多展开的节点数；0 = 不生成、不加载词典（词典取 rime_dir/cn_dicts）
    int n_seq_max = 0;                // 旧口径：候选上限 = n_seq_max - 1；0 = 默认（11 个候选）
    int poll = 0;                     // 常驻线程池的自旋程度 0~100；0 = 做完立即睡眠
    int idle_sec = 0;                 // 屏幕亮着时的空闲卸载时限；0 = 不自动卸载
    int screen_off_sec = 0;           // 熄屏后的空闲卸载时限；0 = 沿用亮屏时限
    int orphan_sec = 600;             // 状态目录消失超过这么久就退出；0 = 不检查
    int budget_ms = 45;               // 版本 1 客户端（S 请求）的打分时限：allow_sync = false
    int sync_budget_ms = 80;          //                                   allow_sync = true
    // 监督进程的节奏（测试时调短；正常使用保持默认）
    int heartbeat_ms = 3000;          // 心跳间隔；连续 3 次无应答判定工作进程无响应，启动后的宽限期为它的 3 倍多一点
    int max_backoff_s = 30;           // 重启退避的上限
    // 监督进程传给子进程
    int restarts = 0;
    std::string last_exit = "none";
    std::vector<std::string> raw_args;   // 原样传给子进程的参数
    // 嵌入方式：工作进程跑在别的进程里（Android 应用自己的推理服务，见 daemon/embedded.h），不由命令行设置。
    // 不装信号处理（宿主进程的信号归宿主管），端口被占时等它空出来而不是退出，令牌在监听成功之后才写。
    bool embedded = false;
};

// 解析失败时打印用法并返回 false（exit_code 置为 64）
bool parse_options(int argc, char ** argv, Options * out, int * exit_code);
void print_usage();

}  // namespace suzu::daemon
