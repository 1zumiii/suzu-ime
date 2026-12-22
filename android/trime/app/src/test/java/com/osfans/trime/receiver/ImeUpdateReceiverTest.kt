// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.receiver

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class ImeUpdateReceiverTest :
    StringSpec({
        val main = "test.ime"
        val ime = "test.ime/.Keyboard"
        val helpers = listOf("test.ime:ime_update", "test.ime:suzu_ai")

        "helper processes do not imply that the keyboard process started" {
            needsImeRecovery(ime, ime, main, helpers) shouldBe true
            needsImeRecovery(ime, ime, main, emptyList()) shouldBe true
        }

        "leave a normally restarted keyboard alone" {
            needsImeRecovery(ime, ime, main, helpers + main) shouldBe false
        }

        "never start an unselected keyboard" {
            needsImeRecovery(null, ime, main, helpers) shouldBe false
            needsImeRecovery("other/.Keyboard", ime, main, helpers) shouldBe false
        }
    })
