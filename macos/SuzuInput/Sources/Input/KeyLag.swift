import Foundation

/// 按键送到这里时已经晚了多久。上一键还在等模型排序时，后面的键在系统里排队，等轮到它们已经过了一阵。
/// 核心据此先不等模型，手停下来再补排（SUZU_CMD_KEY_LATE）
struct KeyLag {
    /// 系统转发按键本来就要几毫秒，按最近见过的最短时间扣掉
    private var usual = TimeInterval.infinity
    private var finished: TimeInterval = 0
    private var took: TimeInterval = 0

    /// 毫秒；没有排队时为 0
    mutating func measure(pressed: TimeInterval, now: TimeInterval) -> Int32 {
        var late: TimeInterval = 0
        let age = now - pressed
        if age >= 0, age < 5 {
            usual = min(usual, age)
            late = age - usual
        }
        // 上一键刚处理完，这一键就到了：多半已经在等。有的应用转发的按键不带原来的时间
        if took > 0.05, now - finished < 0.012 { late = max(late, 0.05) }
        return Int32((late * 1000).rounded())
    }

    mutating func done(from start: TimeInterval, now: TimeInterval) { (finished, took) = (now, now - start) }
}
