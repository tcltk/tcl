source [file join [file dirname [file normalize [info script]]] .. protocole.tcl]
set p [open |[list [file normalize [file join [file dirname [file normalize [info script]]] ard_host]] 2>@stderr] r+]
ard::lien $p $p
puts "pinMode : [ard::pinMode 13 OUTPUT]"
ard::digitalWrite 13 HIGH
for {set i 0} {$i < 3} {incr i} {set v [ard::analogRead 14]; ard::analogWrite 9 [expr {$v/4}]; puts "A0=$v"}
catch {ard::analogWrite 4 10} m; puts "pwm 4 : $m"
catch {ard::analogRead 13} m; puts "read 13 : $m"
puts -nonewline $p "\xaa\x09\x00"; flush $p
catch {ard::reponse $p lire} m; puts "genre 9 : $m"
close $p
