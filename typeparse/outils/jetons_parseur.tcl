# jetons_parseur.tcl — vide les jetons de Tcl_ParseCommand (testparser) pour
# chaque commande de chaque fichier : comparer deux versions du parseur.
#   tcltest jetons_parseur.tcl SORTIE FICHIER...
#   (par ex. tests/*.test, tests_tclsh/*.tcl, library/*.tcl, jetons_cas_limites.tcl)
set out [open [lindex $argv 0] w]
fconfigure $out -encoding utf-8
foreach f [lrange $argv 1 end] {
    if {[catch {set fh [open $f]; fconfigure $fh -encoding utf-8; set s [read $fh]; close $fh}]} continue
    puts $out "### $f"
    set n 0
    while {[string length $s] > 0 && $n < 20000} {
        incr n
        if {[catch {testparser $s 0} r]} { puts $out "ERR [string range $r 0 200]"; set i [string first "\n" $s]; if {$i < 0} break; set s [string range $s [expr {$i+1}] end]; continue }
        set rest [lindex $r end]
        puts $out [lrange $r 0 end-1]
        if {[string length $rest] >= [string length $s]} break
        set s $rest
    }
}
close $out
