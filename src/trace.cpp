#include "rs7000lcd/trace.hpp"

#include <fstream>
#include <sstream>

namespace rs7000lcd {

std::string replay_trace(const std::string& text, TraceSink& sink) {
    std::istringstream in(text);
    std::string line;
    int ln = 0;
    auto err = [&](const std::string& m) { return "line " + std::to_string(ln) + ": " + m; };
    while (std::getline(in, line)) {
        ++ln;
        if (auto h = line.find('#'); h != std::string::npos) line.erase(h);
        std::istringstream ls(line);
        std::string op;
        if (!(ls >> op)) continue;
        if (op == "C" || op == "D") {
            std::string tok;
            bool any = false;
            while (ls >> tok) {
                unsigned v;
                try { v = std::stoul(tok, nullptr, 16); } catch (...) { return err("bad hex byte '" + tok + "'"); }
                if (v > 0xFF) return err("byte out of range '" + tok + "'");
                if (op == "C") sink.command(uint8_t(v)); else sink.data(uint8_t(v));
                any = true;
            }
            if (!any) return err("no bytes");
        } else if (op == "F") {
            std::string b, n;
            if (!(ls >> b >> n)) return err("F needs <byte> <count>");
            unsigned v;
            unsigned long cnt;
            try { v = std::stoul(b, nullptr, 16); cnt = std::stoul(n, nullptr, 10); } catch (...) { return err("bad F operands"); }
            if (v > 0xFF) return err("byte out of range");
            for (unsigned long i = 0; i < cnt; ++i) sink.data(uint8_t(v));
        } else if (op == "T") {
            unsigned long ms;
            if (!(ls >> ms)) return err("T needs milliseconds");
            sink.advance_ms(ms);
        } else if (op == "S") {
            sink.status_read();
        } else {
            return err("unknown op '" + op + "'");
        }
    }
    return {};
}

namespace {
class LcdSink : public TraceSink {
public:
    explicit LcdSink(Rs7000Lcd& l) : lcd_(l) {}
    void command(uint8_t c) override { lcd_.write16(2, c); }
    void data(uint8_t d) override { lcd_.write16(0, d); }
    void status_read() override { (void)lcd_.read16(0); }
    void advance_ms(uint64_t ms) override { lcd_.tick(ms * 1000000ull); }
private:
    Rs7000Lcd& lcd_;
};
}  // namespace

std::string replay_trace_text(Rs7000Lcd& lcd, const std::string& text) {
    LcdSink s(lcd);
    return replay_trace(text, s);
}

std::string replay_trace_file(Rs7000Lcd& lcd, const std::string& path) {
    std::ifstream f(path);
    if (!f) return "cannot open " + path;
    std::stringstream ss;
    ss << f.rdbuf();
    return replay_trace_text(lcd, ss.str());
}

}  // namespace rs7000lcd
