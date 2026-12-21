if {![package vsatisfies [package provide Tcl] 8.6-]} {return}
package ifneeded http 2.10.3 [list source -encoding utf-8 [file join $dir http.tcl]]
