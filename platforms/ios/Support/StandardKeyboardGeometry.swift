import UIKit
import RimesCore

enum StandardKeyControl: String, CaseIterable {
    case space, backspace, enter, shift, numbers, language, emoji, buffer
    case symbols, punctuation
    /// Nine-key 重输: clears the composition.
    case reset
}

/// Proportions of the nine-key layout, measured from the reference in
/// `docs/plans/assets/nine-key-reference.webp`. Android copies these ratios, so
/// change them here and nowhere else. Every width is relative to one letter column.
enum NineKeyProportions {
    /// The punctuation list on the left and the Delete / 重输 / 换行 column on the right.
    static let sideColumn: CGFloat = 0.85
    /// 123 and 中/英 on the bottom row, either side of Space.
    static let bottomKey: CGFloat = 0.6
    /// Marks shown at once in the punctuation list, which spans the top three rows.
    static let visiblePunctuation: CGFloat = 4
    /// Superscript digit size relative to the key height.
    static let digitHeight: CGFloat = 0.2
    /// Letter columns: 1 @#, 2 ABC … 9 WXYZ.
    static let letterColumns: CGFloat = 3
    /// Width of one letter column for a keyboard `width` points wide with `gap` between keys.
    static func letterColumn(width: CGFloat, gap: CGFloat) -> CGFloat {
        (width - 4 * gap) / (letterColumns + 2 * sideColumn)
    }
}
enum StandardKeyboardMode: Equatable { case qwerty, nineKey, numeric, symbols }

struct StandardKeyboardGeometry {
    var keys: [(text: String, label: String, frame: CGRect)] = []
    var controls: [StandardKeyControl: CGRect] = [:]
    var height: CGFloat
    static func height(landscape: Bool, percent: Int = 100) -> CGFloat { (landscape ? 143 : 206) * CGFloat(min(130, max(100, percent))) / 100 }

    /// `chinese` swaps the number and symbol rows for the marks Chinese input types.
    static func make(width: CGFloat, mode: StandardKeyboardMode, landscape: Bool, chinese: Bool = false, numericNineGrid: Bool = false, availableHeight: CGFloat? = nil) -> Self {
        let height = max(1, availableHeight ?? height(landscape: landscape)), gap: CGFloat = landscape ? 5 : 6
        let rowGap: CGFloat = landscape ? 5 : 10, rowHeight = (height - rowGap * 3) / 4
        let width = max(1, width)
        var value = Self(height: height)
        func rect(_ x: CGFloat, _ row: Int, _ w: CGFloat, span: Int = 1) -> CGRect {
            CGRect(x: x, y: CGFloat(row) * (rowHeight + rowGap), width: max(1, w),
                   height: CGFloat(span) * rowHeight + CGFloat(span - 1) * rowGap)
        }
        if mode == .numeric && numericNineGrid {
            let unit = (width - gap * 3) / 4
            func cell(_ c: Int, _ r: Int, rows: Int = 1) -> CGRect { rect(CGFloat(c) * (unit + gap), r, unit, span: rows) }
            for digit in 1...9 { value.keys.append((String(digit), String(digit), cell((digit - 1) % 3, (digit - 1) / 3))) }
            value.keys.append(("0", "0", cell(1, 3))); value.keys.append((".", ".", cell(2, 3)))
            value.controls = [.numbers: cell(0, 3), .backspace: cell(3, 0), .symbols: cell(3, 1), .enter: cell(3, 2, rows: 2)]
            return value
        }
        if mode == .nineKey {
            // 标点 | 1 2 3 | ⌫
            // 标点 | 4 5 6 | 重输
            // 标点 | 7 8 9 | 换行
            // 符号 | 123  space  中/英 | 换行
            let unit = NineKeyProportions.letterColumn(width: width, gap: gap)
            let side = unit * NineKeyProportions.sideColumn
            let center = side + gap, right = width - side
            func letter(_ column: Int, _ row: Int) -> CGRect { rect(center + CGFloat(column) * (unit + gap), row, unit) }
            value.controls = [.punctuation: rect(0, 0, side, span: 3), .symbols: rect(0, 3, side),
                              .backspace: rect(right, 0, side), .reset: rect(right, 1, side),
                              .enter: rect(right, 2, side, span: 2)]
            let bottom = unit * NineKeyProportions.bottomKey, span = 3 * unit + 2 * gap
            value.controls[.numbers] = rect(center, 3, bottom)
            value.controls[.space] = rect(center + bottom + gap, 3, span - 2 * (bottom + gap))
            value.controls[.language] = rect(center + span - bottom, 3, bottom)
            for (index, label) in ["@#", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ"].enumerated() {
                value.keys.append((String(index + 1), label, letter(index % 3, index / 3)))
            }
            return value
        }
        let unit = (width - 9 * gap) / 10
        let rows: [String] = mode == .qwerty ? ["qwertyuiop", "asdfghjkl", "zxcvbnm"]
            : PunctuationLayout.rows(symbols: mode == .symbols, chinese: chinese)
        let sideWidth = max(unit, width * 0.115)
        for (row, letters) in rows.enumerated() {
            // As on iOS, the punctuation row of the number and symbol pages spans the
            // gap between the side keys: wider caps, evenly spaced, no empty ends.
            if mode != .qwerty && row == 2 && !letters.isEmpty {
                let count = CGFloat(letters.count), edge = gap * 2
                let span = width - 2 * (sideWidth + edge)
                let keyWidth = min(unit * 1.45, (span - gap * (count - 1)) / count)
                let space = count > 1 ? (span - keyWidth * count) / (count - 1) : 0
                let start = count > 1 ? sideWidth + edge : (width - keyWidth) / 2
                for (index, letter) in letters.enumerated() {
                    let key = String(letter)
                    value.keys.append((key, key, rect(start + CGFloat(index) * (keyWidth + space), row, keyWidth)))
                }
                continue
            }
            let occupied = CGFloat(letters.count) * unit + CGFloat(letters.count - 1) * gap
            let start = (width - occupied) / 2
            for (index, letter) in letters.enumerated() {
                let key = String(letter)
                // Lowercase by default, as on iOS; the surface capitalises while Shift is on.
                value.keys.append((key, key, rect(start + CGFloat(index) * (unit + gap), row, unit)))
            }
        }
        value.controls[mode == .qwerty ? .shift : .symbols] = rect(0, 2, sideWidth)
        value.controls[.backspace] = rect(width - sideWidth, 2, sideWidth)
        // Keep a wide Space, explicit language switch and host-labelled Return.
        // 123 | 中/英 | space | return, as in the nine-key layout. No emoji key.
        let weights: [(StandardKeyControl, CGFloat)] = [(.numbers, 0.85), (.language, 0.85), (.space, 6.4), (.enter, 1.9)]
        let footerUnit = (width - gap * CGFloat(weights.count - 1)) / 10
        var x: CGFloat = 0
        for (key, weight) in weights {
            value.controls[key] = rect(x, 3, footerUnit * weight)
            x += footerUnit * weight + gap
        }
        return value
    }
}
