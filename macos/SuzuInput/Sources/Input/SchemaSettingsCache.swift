import Foundation

/// 从方案配置读出、按核心缓存的设置。部署完成、换核心、重读设置时一起清掉重读
extension SuzuApp {
    nonisolated(unsafe) static var cursorSwapSetting: Bool?

    static func resetSchemaCache() {
        cursorSwapSetting = nil
        BadgeGlyph.customMarks = ["llm_rerank/badge", "llm_rerank/badge2"].compactMap { key in
            guard let mark = core?.schemaString(key), !mark.isEmpty,
                  !mark.unicodeScalars.allSatisfy({ [0x25C7, 0x25C8, 0x2756, 0xFE0E].contains($0.value) }) else { return nil }
            return mark
        }
    }
}
