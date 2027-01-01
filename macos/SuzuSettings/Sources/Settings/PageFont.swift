import SwiftUI

/// 设置页面的字号，每一档都比系统大一号。绘境是紧凑的工作台，不用这一套
extension Font {
    static let pageLargeTitle = Font.system(size: 27)
    static let pageTitle = Font.system(size: 23)
    static let pageTitle2 = Font.system(size: 18)
    static let pageTitle3 = Font.system(size: 16)
    static let pageHeadline = Font.system(size: 14, weight: .semibold)
    static let pageBody = Font.system(size: 14)
    static let pageCallout = Font.system(size: 13)
    static let pageSubheadline = Font.system(size: 12)
    static let pageCaption = Font.system(size: 11)
}
