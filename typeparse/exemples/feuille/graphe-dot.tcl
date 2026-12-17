# Écrit le graphe de la poutre d'exemple (poutre.dot) ; dot -Tsvg poutre.dot > poutre.svg
source [file join [file dirname [info script]] poutre.tcl]
Sheet create s
poutre s
set f [open [file join [file dirname [info script]] poutre.dot] w]
puts $f [s dot]
close $f
