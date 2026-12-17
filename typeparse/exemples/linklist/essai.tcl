source linklist.tcl
proc t {l s} { if {[catch {uplevel 1 $s} r]} {set r "ERR $r"}; puts [format "%-22s %s" $l $r] }
t new      {linklist new H}
t append   {linklist append H {n 1} {n 2}}
t prepend  {linklist prepend H {n 0}}
t insert   {linklist insert H 2 {n 1.5}}
t H        {set H}
t length   {set H(length)}
t lindex   {linklist lindex $H 2}
t set      {linklist set H 0 {n zero}}
t walk     {set r {}; linklist walk $H d {lappend r [dict get $d n]}; set r}
t hors     {linklist lindex $H 9}
t type     {type get $H(first)}
