import Foundation

/// 场景文件用的 JSON：键的顺序和数字的写法照原样保留，只有改过的地方会变
enum SceneJSON: Equatable, Sendable {
    case null
    case bool(Bool)
    case number(String)      // 文件里的原文
    case string(String)
    case array([SceneJSON])
    case object([Field])

    struct Field: Equatable, Sendable { var key: String; var value: SceneJSON }

    // MARK: 取值

    var string: String? { if case .string(let s) = self { s } else { nil } }
    var double: Double? { if case .number(let s) = self { Double(s) } else { nil } }
    var bool: Bool? { if case .bool(let b) = self { b } else { nil } }
    var isObject: Bool { if case .object = self { true } else { false } }
    var fields: [Field] { if case .object(let f) = self { f } else { [] } }
    var items: [SceneJSON] {
        get { if case .array(let a) = self { a } else { [] } }
        set { self = .array(newValue) }
    }

    /// 改已有的键时位置不变，新的键加在最后，设为 nil 即删掉
    subscript(key: String) -> SceneJSON? {
        get { fields.first { $0.key == key }?.value }
        set {
            guard case .object(var f) = self else { return }
            let at = f.firstIndex { $0.key == key }
            switch (at, newValue) {
            case (let i?, let v?): f[i].value = v
            case (let i?, nil): f.remove(at: i)
            case (nil, let v?): f.append(Field(key: key, value: v))
            case (nil, nil): return
            }
            self = .object(f)
        }
    }

    static func number(_ v: Double) -> SceneJSON {
        .number(v == v.rounded() && abs(v) < 1e15 ? String(Int64(v)) : "\(v)")
    }
    static func numbers(_ v: [Double]) -> SceneJSON { .array(v.map(number)) }
    static func fields(_ f: KeyValuePairs<String, SceneJSON>) -> SceneJSON { .object(f.map { Field(key: $0.key, value: $0.value) }) }

    // MARK: 写出

    func text(indented: Bool) -> String {
        var out = ""
        write(to: &out, indent: indented ? 0 : nil)
        return out
    }

    private func write(to out: inout String, indent: Int?) {
        func list<T>(_ open: String, _ close: String, _ items: [T], _ each: (T, Int?) -> Void) {
            guard !items.isEmpty else { out += open + close; return }
            out += open
            for (i, item) in items.enumerated() {
                if i > 0 { out += "," }
                if let indent { out += "\n" + String(repeating: "  ", count: indent + 1) }
                each(item, indent.map { $0 + 1 })
            }
            if let indent { out += "\n" + String(repeating: "  ", count: indent) }
            out += close
        }
        switch self {
        case .null: out += "null"
        case .bool(let b): out += b ? "true" : "false"
        case .number(let s): out += s
        case .string(let s): Self.quote(s, to: &out)
        case .array(let a): list("[", "]", a) { $0.write(to: &out, indent: $1) }
        case .object(let f):
            list("{", "}", f) {
                Self.quote($0.key, to: &out)
                out += indent == nil ? ":" : ": "
                $0.value.write(to: &out, indent: $1)
            }
        }
    }

    private static func quote(_ s: String, to out: inout String) {
        out += "\""
        for u in s.unicodeScalars {
            switch u {
            case "\"": out += "\\\""
            case "\\": out += "\\\\"
            case "\n": out += "\\n"
            case "\r": out += "\\r"
            case "\t": out += "\\t"
            case _ where u.value < 0x20 || u.value == 0x7F: out += String(format: "\\u%04X", u.value)
            default: out.unicodeScalars.append(u)
            }
        }
        out += "\""
    }

    // MARK: 读入

    /// 不是合法的 JSON，或对象里有重复的键时返回 nil
    static func parse(_ text: String) -> SceneJSON? {
        var p = Parser(bytes: Array(text.utf8))
        if p.bytes.starts(with: [0xEF, 0xBB, 0xBF]) { p.at = 3 }
        guard let v = p.value(depth: 0) else { return nil }
        p.skipSpace()
        return p.at == p.bytes.count ? v : nil
    }

    private struct Parser {
        let bytes: [UInt8]
        var at = 0

        var next: UInt8? { at < bytes.count ? bytes[at] : nil }

        mutating func skipSpace() { while let c = next, c == 0x20 || c == 0x0A || c == 0x0D || c == 0x09 { at += 1 } }

        mutating func take(_ c: Character) -> Bool {
            skipSpace()
            guard next == c.asciiValue else { return false }
            at += 1
            return true
        }

        mutating func word(_ w: String, _ v: SceneJSON) -> SceneJSON? {
            guard bytes[at...].starts(with: w.utf8) else { return nil }
            at += w.utf8.count
            return v
        }

        mutating func value(depth: Int) -> SceneJSON? {
            guard depth < 64 else { return nil }
            skipSpace()
            switch next {
            case UInt8(ascii: "{"):
                at += 1
                var out: [Field] = [], seen = Set<String>()
                if take("}") { return .object([]) }
                repeat {
                    skipSpace()
                    guard let key = string(), seen.insert(key).inserted, take(":"), let v = value(depth: depth + 1) else { return nil }
                    out.append(Field(key: key, value: v))
                } while take(",")
                return take("}") ? .object(out) : nil
            case UInt8(ascii: "["):
                at += 1
                var out: [SceneJSON] = []
                if take("]") { return .array([]) }
                repeat {
                    guard let v = value(depth: depth + 1) else { return nil }
                    out.append(v)
                } while take(",")
                return take("]") ? .array(out) : nil
            case UInt8(ascii: "\""): return string().map(SceneJSON.string)
            case UInt8(ascii: "t"): return word("true", .bool(true))
            case UInt8(ascii: "f"): return word("false", .bool(false))
            case UInt8(ascii: "n"): return word("null", .null)
            default: return number()
            }
        }

        mutating func number() -> SceneJSON? {
            let start = at
            func digits() -> Bool {
                let from = at
                while let c = next, c >= 0x30, c <= 0x39 { at += 1 }
                return at > from
            }
            if next == UInt8(ascii: "-") { at += 1 }
            let zero = next == UInt8(ascii: "0"), first = at
            guard digits(), !zero || at == first + 1 else { return nil }
            if next == UInt8(ascii: ".") { at += 1; guard digits() else { return nil } }
            if next == UInt8(ascii: "e") || next == UInt8(ascii: "E") {
                at += 1
                if next == UInt8(ascii: "+") || next == UInt8(ascii: "-") { at += 1 }
                guard digits() else { return nil }
            }
            return .number(String(decoding: bytes[start..<at], as: UTF8.self))
        }

        mutating func string() -> String? {
            guard next == UInt8(ascii: "\"") else { return nil }
            at += 1
            var out: [UInt8] = []
            while let c = next {
                at += 1
                switch c {
                case UInt8(ascii: "\""): return String(validating: out, as: UTF8.self)
                case UInt8(ascii: "\\"):
                    guard let e = next else { return nil }
                    at += 1
                    switch e {
                    case UInt8(ascii: "n"): out.append(0x0A)
                    case UInt8(ascii: "r"): out.append(0x0D)
                    case UInt8(ascii: "t"): out.append(0x09)
                    case UInt8(ascii: "b"): out.append(0x08)
                    case UInt8(ascii: "f"): out.append(0x0C)
                    case UInt8(ascii: "\""), UInt8(ascii: "\\"), UInt8(ascii: "/"): out.append(e)
                    case UInt8(ascii: "u"):
                        guard var code = hex4() else { return nil }
                        if (0xD800..<0xDC00).contains(code) {
                            guard bytes[at...].starts(with: Array("\\u".utf8)) else { return nil }
                            at += 2
                            guard let low = hex4(), (0xDC00..<0xE000).contains(low) else { return nil }
                            code = 0x10000 + (code - 0xD800) << 10 + (low - 0xDC00)
                        }
                        guard let u = Unicode.Scalar(code) else { return nil }
                        out.append(contentsOf: Array(String(Character(u)).utf8))
                    default: return nil
                    }
                case 0..<0x20: return nil
                default: out.append(c)
                }
            }
            return nil
        }

        mutating func hex4() -> UInt32? {
            guard at + 4 <= bytes.count, bytes[at..<at + 4].allSatisfy({ isxdigit(Int32($0)) != 0 }) else { return nil }
            defer { at += 4 }
            return UInt32(String(decoding: bytes[at..<at + 4], as: UTF8.self), radix: 16)
        }
    }
}
