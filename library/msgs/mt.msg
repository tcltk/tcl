# created by tools/loadICU.tcl -- do not edit
namespace eval ::tcl::clock {
    ::msgcat::mcset mt DAYS_OF_WEEK_ABBREV [list \
        "Ħad"\
        "Tne"\
        "Tli"\
        "Erb"\
        "Ħam"\
        "Ġim"\
        "Sib"]
    ::msgcat::mcset mt DAYS_OF_WEEK_FULL [list \
        "Il-Ħadd"\
        "It-Tnejn"\
        "It-Tlieta"\
        "L-Erbgħa"\
        "Il-Ħamis"\
        "Il-Ġimgħa"\
        "Is-Sibt"]
    ::msgcat::mcset mt MONTHS_ABBREV [list \
        "Jan"\
        "Fra"\
        "Mar"\
        "Apr"\
        "Mej"\
        "Ġun"\
        "Lul"\
        "Aww"\
        "Set"\
        "Ott"\
        "Nov"\
        "Diċ"\
        ""]
    ::msgcat::mcset mt MONTHS_FULL [list \
        "Jannar"\
        "Frar"\
        "Marzu"\
        "April"\
        "Mejju"\
        "Ġunju"\
        "Lulju"\
        "Awwissu"\
        "Settembru"\
        "Ottubru"\
        "Novembru"\
        "Diċembru"\
        ""]
    ::msgcat::mcset mt BCE "QK"
    ::msgcat::mcset mt CE "WK"
    ::msgcat::mcset mt DATE_FORMAT "%A, %e ta %B, %Y"
    ::msgcat::mcset mt TIME_FORMAT_12 "%l:%M:%S %P"
    ::msgcat::mcset mt DATE_TIME_FORMAT "%A, %e ta %B, %Y %l:%M:%S %P %z"
}
