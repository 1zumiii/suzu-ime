// 语音识别的独立进程，由桌面端的输入法按需启动：标准输入收录音，标准输出回文字。输入关闭就退出。
// 用法：suzu-voice <识别模型> <断句模型> <语言模型> <词表> <词典缓存> <线程数> <词典…>
//
// 两个方向的消息格式相同：种类（1 字节）、会话号（4 字节）、长度（4 字节）、内容，整数都是小端。
//   收：S 开始一次听写，A 录音（16 kHz 单声道 16 位），F 说完了，C 不要了
//   发：P 这一句到目前为止的文字，还会变；T 一句说完、纠错后的文字；D 这次听写结束；E 模型加载失败
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "voice/recognizer.h"

namespace {

using namespace suzu::voice;

struct Message {
    char kind = 0;
    uint32_t session = 0;
    std::vector<char> body;
};

constexpr uint32_t kLongest = 1 << 20;

uint32_t number(const unsigned char * p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

bool receive(Message * m) {
    unsigned char head[9];
    if (fread(head, 1, sizeof head, stdin) != sizeof head) return false;
    m->kind = (char)head[0];
    m->session = number(head + 1);
    const uint32_t size = number(head + 5);
    if (size > kLongest) return false;
    m->body.resize(size);
    return size == 0 || fread(m->body.data(), 1, size, stdin) == size;
}

void send(char kind, uint32_t session, const std::string & text = {}) {
    unsigned char head[9] = {(unsigned char)kind};
    const uint32_t size = (uint32_t)text.size();
    for (int i = 0; i < 4; i++) {
        head[1 + i] = (unsigned char)(session >> 8 * i);
        head[5 + i] = (unsigned char)(size >> 8 * i);
    }
    fwrite(head, 1, sizeof head, stdout);
    fwrite(text.data(), 1, text.size(), stdout);
    fflush(stdout);
}

// 模型加载和识别期间也一直收，对方写录音不会卡住
class Inbox {
public:
    void read() {
        for (Message m; receive(&m);) {
            std::lock_guard<std::mutex> lock(mutex_);
            messages_.push_back(std::move(m));
            changed_.notify_one();
            m = {};
        }
        std::_Exit(0);   // 输入法不要了，正在识别的也不必做完
    }

    Message next() {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [&] { return !messages_.empty(); });
        Message m = std::move(messages_.front());
        messages_.pop_front();
        return m;
    }

    bool empty() {
        std::lock_guard<std::mutex> lock(mutex_);
        return messages_.empty();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Message> messages_;
};

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 7) return 2;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    static Inbox inbox;
    std::thread([] { inbox.read(); }).detach();

    CorrectorOptions opt;
    opt.model_path = argv[3];
    opt.vocab_path = argv[4];
    opt.dictionary_cache = argv[5];
    opt.n_threads = atoi(argv[6]);
    for (int i = 7; i < argc; i++) opt.dictionaries.push_back(argv[i]);
    std::string err;
    auto corrector = Corrector::load(opt, &err);   // 纠错用的文件有问题时只识别，不纠错
    if (!corrector) fprintf(stderr, "correction off: %s\n", err.c_str());
    auto voice = Recognizer::load(argv[1], argv[2], opt.n_threads, std::move(corrector), &err);
    if (!voice) {
        fprintf(stderr, "%s\n", err.c_str());
        send('E', 0);
        return 1;
    }

    uint32_t session = 0;
    std::vector<int16_t> pcm;
    for (;;) {
        const Message m = inbox.next();
        switch (m.kind) {
        case 'S':
            session = m.session;
            voice->reset();
            break;
        case 'A': {
            if (m.session != session) break;
            pcm.resize(m.body.size() / sizeof(int16_t));
            memcpy(pcm.data(), m.body.data(), pcm.size() * sizeof(int16_t));
            const std::string text = voice->feed(pcm.data(), pcm.size());
            if (!text.empty()) send('T', session, text);
            // 录音积压时先赶上进度
            if (inbox.empty()) {
                const std::string partial = voice->partial();
                if (!partial.empty()) send('P', session, partial);
            }
            break;
        }
        case 'F':
            if (m.session == session) {
                const std::string text = voice->finish();
                if (!text.empty()) send('T', session, text);
            }
            send('D', m.session);
            break;
        case 'C':
            session = 0;
            voice->reset();
            break;
        default:
            break;
        }
    }
}
