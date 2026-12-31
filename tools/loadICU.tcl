#----------------------------------------------------------------------
#
# loadICU.tcl --
#
#	Extracts locale strings from the ICU4C locale data
#	(https://github.com/unicode-org/icu, icu4c/source/data/locales)
#	and makes Tcl message catalogs for the 'clock' command.
#
# Usage:
#	tclsh loadICU.tcl sourceDir destDir ?locale ...?
#
# Parameters:
#	sourceDir -- Path name of the icu4c/source/data/locales directory
#		     of an ICU source tree.
#	destDir -- Directory into which the Tcl message catalogs should go.
#	locale -- Tcl names of the locales to generate (e.g. uk, de_at).
#		  By default, the locales that already have a message
#		  catalog in destDir.
#
# Results:
#	None.
#
# Side effects:
#	Creates the message catalogs, in UTF-8.
#
#----------------------------------------------------------------------
#
# Copyright © 2004 Kevin B. Kenny.  All rights reserved.
# See the file "license.terms" for information on usage and redistribution
# of this file, and for a DISCLAIMER OF ALL WARRANTIES.
#----------------------------------------------------------------------

namespace eval loadICU {
    variable icuDir
    variable cache {}

    # The message catalog of the root locale, as defined in clock.tcl.
    # Catalogs of languages contain only what differs from it, catalogs
    # of countries only what differs from their language.

    variable root {
	DAYS_OF_WEEK_ABBREV {Sun Mon Tue Wed Thu Fri Sat}
	DAYS_OF_WEEK_FULL {Sunday Monday Tuesday Wednesday Thursday Friday
	    Saturday}
	MONTHS_ABBREV {Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec}
	MONTHS_FULL {January February March April May June July August
	    September October November December}
	BCE B.C.E.
	CE C.E.
	AM am
	PM pm
	DATE_FORMAT %m/%d/%Y
	TIME_FORMAT %H:%M:%S
	TIME_FORMAT_12 {%I:%M:%S %P}
	DATE_TIME_FORMAT {%a %b %e %H:%M:%S %Y}
	LOCALE_DATE_FORMAT %m/%d/%Y
	LOCALE_TIME_FORMAT %H:%M:%S
	LOCALE_DATE_TIME_FORMAT {%a %b %e %H:%M:%S %Y}
	LOCALE_ERAS {}
	LOCALE_YEAR_FORMAT %EC%Ey
    }
    set t {}
    for {set i 0} {$i < 100} {incr i} {
	lappend t [format %02d $i]
    }
    dict set root LOCALE_NUMERALS $t
    unset t i

    # Keys in the order they are written; the lists are written one
    # element per line.

    variable listKeys {
	DAYS_OF_WEEK_ABBREV DAYS_OF_WEEK_FULL MONTHS_ABBREV MONTHS_FULL
    }
    variable keys {
	DAYS_OF_WEEK_ABBREV DAYS_OF_WEEK_FULL MONTHS_ABBREV MONTHS_FULL
	BCE CE AM PM DATE_FORMAT TIME_FORMAT TIME_FORMAT_12 DATE_TIME_FORMAT
	LOCALE_NUMERALS LOCALE_DATE_FORMAT LOCALE_TIME_FORMAT
	LOCALE_DATE_TIME_FORMAT LOCALE_ERAS LOCALE_YEAR_FORMAT
    }

    # Values that differ from ICU: data ICU does not provide in a form Tcl
    # can use (Chinese numerals, Japanese eras, the CJK LOCALE_* formats),
    # and the decisions made for the Tcl catalogs, such as date and time
    # formats on which ICU disagrees with glibc and FreeBSD.  They are
    # kept in loadICU.overrides next to this script, as a dictionary
    # {locale {key value ...} ...}; lines starting with "#" are comments.

    variable overrides {}

    # Locales being generated, and their computed catalogs.

    variable locales {}
    variable catalogs {}
}

#----------------------------------------------------------------------
#
# loadICU::Tokenize --
#
#	Splits an ICU resource bundle source into tokens: quoted strings,
#	braces, commas and bare words.  Comments are dropped.
#
#----------------------------------------------------------------------

proc loadICU::Tokenize {data} {
    set re {"(?:[^"\\]|\\.)*"|[{},]|//[^\n]*|/\*(?:[^*]|\*+[^*/])*\*+/|[^\s{},"]+}
    set tokens {}
    foreach t [regexp -all -inline $re $data] {
	if {![string match //* $t] && ![string match /\\** $t]} {
	    lappend tokens $t
	}
    }
    return $tokens
}

#----------------------------------------------------------------------
#
# loadICU::Parse --
#
#	Parses an ICU resource bundle source.  Values are tagged lists:
#	{T dict} for a table, {A list} for an array, {S string} for a
#	string, {L path} for an alias and {X tokens} for anything else
#	(integers, binary data).
#
#----------------------------------------------------------------------

proc loadICU::Parse {data} {
    variable toks [Tokenize [string trimleft $data \uFEFF]]
    variable pos 0
    set result {}
    while {$pos < [llength $toks]} {
	lassign [ParseResource] key value
	dict set result $key $value
    }
    return $result
}

proc loadICU::Peek {{n 0}} {
    variable toks
    variable pos
    lindex $toks [expr {$pos + $n}]
}

proc loadICU::Next {} {
    variable toks
    variable pos
    set t [lindex $toks $pos]
    incr pos
    return $t
}

proc loadICU::Expect {tok} {
    set t [Next]
    if {$t ne $tok} {
	variable pos
	error "expected \"$tok\", got \"$t\" at token $pos"
    }
}

proc loadICU::IsString {tok} {
    string match {"*} $tok
}

proc loadICU::Unquote {tok} {
    subst -nocommands -novariables [string range $tok 1 end-1]
}

proc loadICU::ParseResource {} {
    set key [Next]
    if {[IsString $key]} {
	set key [Unquote $key]
    }
    set type {}
    regexp {^(.*):([a-z]+)$} $key -> key type
    Expect "\{"
    set value [ParseBody $type]
    Expect "\}"
    return [list $key $value]
}

proc loadICU::ParseStrings {} {
    set s {}
    while {[IsString [Peek]]} {
	append s [Unquote [Next]]
    }
    return $s
}

proc loadICU::ParseBody {type} {
    set t [Peek]
    if {$t eq "\}"} {
	return {T {}}
    }
    switch -- $type {
	alias {
	    return [list L [ParseStrings]]
	}
	int - intvector - bin - import {
	    set x {}
	    while {[Peek] ne "\}"} {
		lappend x [Next]
	    }
	    return [list X $x]
	}
    }
    if {([IsString $t] && [Peek 1] ne "\{") || $t eq "\{"} {
	# A string, or an array of strings and nested arrays/tables.
	set items {}
	set comma 0
	while {[Peek] ne "\}"} {
	    if {[Peek] eq "\{"} {
		Next
		lappend items [ParseBody {}]
		Expect "\}"
	    } else {
		lappend items [list S [ParseStrings]]
	    }
	    if {[Peek] eq ","} {
		Next
		set comma 1
	    }
	}
	if {[llength $items] == 1 && !$comma && [IsString $t]} {
	    return [lindex $items 0]
	}
	return [list A $items]
    }
    if {[Peek 1] eq "\{"} {
	set table {}
	while {[Peek] ne "\}"} {
	    lassign [ParseResource] key value
	    dict set table $key $value
	}
	return [list T $table]
    }
    set x {}
    while {[Peek] ne "\}"} {
	lappend x [Next]
    }
    return [list X $x]
}

#----------------------------------------------------------------------
#
# loadICU::Load --
#
#	Returns the top-level table of an ICU locale, or {} if there is
#	no such locale.
#
#----------------------------------------------------------------------

proc loadICU::Load {loc} {
    variable cache
    variable icuDir
    if {![dict exists $cache $loc]} {
	set fileName [file join $icuDir $loc.txt]
	if {![file exists $fileName]} {
	    dict set cache $loc {}
	} else {
	    set f [open $fileName r]
	    fconfigure $f -encoding utf-8
	    set data [Parse [read $f]]
	    close $f
	    dict set cache $loc [lindex [dict get $data $loc] 1]
	}
    }
    dict get $cache $loc
}

# Follows "%%ALIAS" (e.g. zh_CN -> zh_Hans_CN, sh -> sr_Latn).

proc loadICU::Resolve {loc} {
    set table [Load $loc]
    if {[dict exists $table %%ALIAS]} {
	return [Resolve [lindex [dict get $table %%ALIAS] 1]]
    }
    return $loc
}

proc loadICU::Parent {loc} {
    set table [Load $loc]
    if {[dict exists $table %%Parent]} {
	return [lindex [dict get $table %%Parent] 1]
    }
    if {$loc eq "root"} {
	return {}
    }
    set i [string last _ $loc]
    if {$i < 0} {
	return root
    }
    return [string range $loc 0 [expr {$i - 1}]]
}

#----------------------------------------------------------------------
#
# loadICU::Get --
#
#	Looks up a resource of a locale by path, following the parent
#	chain and aliases as ICU does.  Returns the tagged value, or
#	throws an error if there is none.
#
#----------------------------------------------------------------------

proc loadICU::Get {reqLoc path} {
    set loc [Resolve $reqLoc]
    while {$loc ne ""} {
	set node [list T [Load $loc]]
	set found 1
	for {set i 0} {$i < [llength $path]} {incr i} {
	    lassign $node tag value
	    if {$tag ne "T" || ![dict exists $value [lindex $path $i]]} {
		set found 0
		break
	    }
	    set node [dict get $value [lindex $path $i]]
	    if {[lindex $node 0] eq "L"} {
		set target [lindex $node 1]
		if {![string match /LOCALE/* $target]} {
		    error "unsupported alias \"$target\""
		}
		set target [split [string range $target 8 end] /]
		return [Get $reqLoc \
			[concat $target [lrange $path [expr {$i + 1}] end]]]
	    }
	}
	if {$found} {
	    return $node
	}
	set loc [Parent $loc]
    }
    error "no resource [join $path /] in $reqLoc"
}

# Returns a list of strings.

proc loadICU::GetStrings {loc path} {
    lassign [Get $loc $path] tag value
    if {$tag eq "A"} {
	return [lmap item $value {lindex $item 1}]
    }
    if {$tag eq "T"} {
	# Eras are tables indexed by number
	set result {}
	for {set i 0} {[dict exists $value $i]} {incr i} {
	    lappend result [lindex [dict get $value $i] 1]
	}
	return $result
    }
    error "[join $path /] in $loc is not a list"
}

#----------------------------------------------------------------------
#
# loadICU::Percentify --
#
#	Converts an ICU date/time pattern to a Tcl [clock format] format.
#	Numeric fields are zero-padded, because [clock format] has no
#	unpadded form; "fullYear" makes two-digit years four-digit.
#
#----------------------------------------------------------------------

proc loadICU::Percentify {pattern {fullYear 0}} {
    # ICU puts no-break spaces before AM/PM and in some dates, and
    # direction marks in right-to-left dates; use plain spaces and no
    # marks, as the C libraries do, so that [clock scan] accepts them.
    set pattern [string map {
	\u202F { } \u00A0 { } \u200E {} \u200F {} \u061C {}
    } $pattern]
    set result {}
    set n [string length $pattern]
    for {set i 0} {$i < $n} {} {
	set c [string index $pattern $i]
	if {$c eq "'"} {
	    # Quoted literal; '' is a single quote.
	    if {[string index $pattern [expr {$i + 1}]] eq "'"} {
		append result '
		incr i 2
		continue
	    }
	    incr i
	    while {$i < $n} {
		set c [string index $pattern $i]
		if {$c eq "'"} {
		    if {[string index $pattern [expr {$i + 1}]] eq "'"} {
			append result '
			incr i 2
			continue
		    }
		    incr i
		    break
		}
		append result [string map {% %%} $c]
		incr i
	    }
	    continue
	}
	if {![regexp {[A-Za-z]} $c]} {
	    append result [string map {% %%} $c]
	    incr i
	    continue
	}
	set j $i
	while {$j < $n && [string index $pattern $j] eq $c} {
	    incr j
	}
	set count [expr {$j - $i}]
	set i $j
	switch -- $c {
	    G {append result %EE}
	    y - u {
		if {$count == 2 && !$fullYear} {
		    append result %y
		} else {
		    append result %Y
		}
	    }
	    M - L {
		append result [lindex {- %m %m %b %B %b} [expr {min($count, 5)}]]
	    }
	    d {append result %d}
	    E - c - e {
		if {$count < 3 && $c ne "E"} {
		    append result %u
		} elseif {$count == 4} {
		    append result %A
		} else {
		    append result %a
		}
	    }
	    H - k {append result %H}
	    h - K {append result %I}
	    m {append result %M}
	    s {append result %S}
	    a - b - B {append result %P}
	    z - Z - O - v - V - X - x {append result %z}
	    default {
		error "unsupported pattern field \"$c\" in \"$pattern\""
	    }
	}
    }
    return $result
}

#----------------------------------------------------------------------
#
# loadICU::Values --
#
#	Returns the complete message catalog of an ICU locale as a dict.
#
#----------------------------------------------------------------------

proc loadICU::Values {loc} {
    set g {calendar gregorian}
    set v {}
    foreach {key path} {
	DAYS_OF_WEEK_ABBREV {dayNames format abbreviated}
	DAYS_OF_WEEK_FULL {dayNames format wide}
	MONTHS_ABBREV {monthNames format abbreviated}
	MONTHS_FULL {monthNames format wide}
    } {
	dict set v $key [GetStrings $loc [concat $g $path]]
    }
    lassign [GetStrings $loc [concat $g {eras abbreviated}]] bce ce
    dict set v BCE $bce
    dict set v CE $ce
    lassign [GetStrings $loc [concat $g AmPmMarkersAbbr]] am pm
    dict set v AM $am
    dict set v PM $pm

    # DateTimePatterns: full, long, medium and short time, then full,
    # long, medium and short date.  An entry may be a list of the
    # pattern and its numbering system.

    set patterns [lmap item [lindex [Get $loc [concat $g DateTimePatterns]] 1] {
	lassign $item tag value
	if {$tag eq "A"} {
	    lindex $value 0 1
	} else {
	    set value
	}
    }]
    set date [Percentify [lindex $patterns 7] 1]
    dict set v DATE_FORMAT $date
    set time [lindex $patterns 2]
    if {[regexp {[hK]} [regsub -all {'[^']*'} $time {}]]} {
	set key TIME_FORMAT_12
    } else {
	set key TIME_FORMAT
    }
    set time [Percentify $time]
    dict set v $key $time
    if {$key eq "TIME_FORMAT"} {
	# The locale uses the 24-hour clock; take the 12-hour format from
	# the pattern for hours, minutes and seconds.
	if {![catch {Get $loc [concat $g availableFormats hms]} hms]
		&& [lindex $hms 0] eq "S"} {
	    dict set v TIME_FORMAT_12 [Percentify [lindex $hms 1]]
	}
    }
    dict set v DATE_TIME_FORMAT "$date $time %z"
    return $v
}

#----------------------------------------------------------------------
#
# loadICU::IcuName, TclParent --
#
#	Locale name conversions: uk_ua -> uk_UA.
#
#----------------------------------------------------------------------

proc loadICU::IcuName {loc} {
    set parts [split $loc _]
    if {[llength $parts] == 1} {
	return $loc
    }
    return [lindex $parts 0]_[string toupper [join [lrange $parts 1 end] _]]
}

proc loadICU::TclParent {loc} {
    set i [string last _ $loc]
    if {$i < 0} {
	return {}
    }
    return [string range $loc 0 [expr {$i - 1}]]
}

#----------------------------------------------------------------------
#
# loadICU::Quote --
#
#	Quotes a string for a message catalog.
#
#----------------------------------------------------------------------

proc loadICU::Quote {s} {
    return \"[string map {\\ \\\\ \" \\\" \[ \\\[ \$ \\\$} $s]\"
}

#----------------------------------------------------------------------
#
# loadICU::Catalog --
#
#	Computes the message catalog of a Tcl locale.
#
# Parameters:
#	loc - Tcl locale name, such as uk or de_at.
#
# Results:
#	Returns a dictionary of the keys that the catalog must set:
#	the ICU values with the overrides applied, without the values
#	that the locale inherits anyway.
#
# The inherited values are those of the parent locale if a catalog is
# generated for it, and the defaults in clock.tcl otherwise, since that
# is what the clock command falls back to.
#
#----------------------------------------------------------------------

proc loadICU::Catalog {loc} {
    variable catalogs
    variable overrides
    variable keys

    if {[dict exists $catalogs $loc]} {
	return [dict get $catalogs $loc]
    }
    set values {}
    set icuLoc [IcuName $loc]
    if {[file exists [file join $::loadICU::icuDir $icuLoc.txt]]} {
	set values [Values $icuLoc]
    }
    set own {}
    if {[dict exists $overrides $loc]} {
	set own [dict get $overrides $loc]
	set values [dict merge $values $own]
    }
    set base [Inherited $loc]

    # The date and time format is the date format followed by the time
    # format, so that it follows the overrides of either of them.

    if {![dict exists $own DATE_TIME_FORMAT]
	    && ([dict exists $own DATE_FORMAT] || [dict exists $own TIME_FORMAT]
	    || [dict exists $own TIME_FORMAT_12])} {
	set all [dict merge $base $values]
	if {[dict exists $values TIME_FORMAT_12]
		&& ![dict exists $values TIME_FORMAT]} {
	    set time [dict get $all TIME_FORMAT_12]
	} else {
	    set time [dict get $all TIME_FORMAT]
	}
	dict set values DATE_TIME_FORMAT "[dict get $all DATE_FORMAT] $time %z"
    }
    set result {}
    foreach key $keys {
	if {[dict exists $values $key]
		&& [dict get $values $key] ne [dict get $base $key]} {
	    dict set result $key [dict get $values $key]
	}
    }
    dict set catalogs $loc $result
    return $result
}

#----------------------------------------------------------------------
#
# loadICU::Inherited --
#
#	Returns the values that a Tcl locale inherits from its parents.
#
#----------------------------------------------------------------------

proc loadICU::Inherited {loc} {
    variable root
    variable locales

    set parent [TclParent $loc]
    if {$parent eq ""} {
	return $root
    }
    set base [Inherited $parent]
    if {$parent in $locales} {
	set base [dict merge $base [Catalog $parent]]
    }
    return $base
}

#----------------------------------------------------------------------
#
# loadICU::Generate --
#
#	Writes the message catalog of a Tcl locale.
#
# Parameters:
#	loc - Tcl locale name, such as uk or de_at.
#	msgFileName - Name of the file to write.
#
# Results:
#	Returns 1 if the file was written, 0 if the locale has nothing
#	to set.
#
#----------------------------------------------------------------------

proc loadICU::Generate {loc msgFileName} {
    variable keys
    variable listKeys
    variable overrides

    set icuLoc [IcuName $loc]
    if {![file exists [file join $::loadICU::icuDir $icuLoc.txt]]
	    && ![dict exists $overrides $loc]} {
	puts stderr "$loc: no ICU locale $icuLoc, skipped"
	return 0
    }
    set values [Catalog $loc]
    if {![dict size $values]} {
	set parent [TclParent $loc]
	puts stderr "$loc: no differences from [expr {$parent eq {} ? {root} : $parent}], skipped"
	return 0
    }

    set lines {}
    dict for {key value} $values {
	if {$key in $listKeys} {
	    if {[string match MONTHS_* $key]} {
		lappend value {}
	    }
	    set cmd "    ::msgcat::mcset $icuLoc $key \[list \\"
	    append cmd \n [join [lmap item $value {
		string cat "        " [Quote $item]
	    }] \\\n] \]
	    lappend lines $cmd
	} else {
	    lappend lines "    ::msgcat::mcset $icuLoc $key [Quote $value]"
	}
    }

    set f [open $msgFileName w]
    fconfigure $f -encoding utf-8 -translation lf
    puts $f "# created by tools/loadICU.tcl -- do not edit"
    puts $f "namespace eval ::tcl::clock \{"
    puts $f [join $lines \n]
    puts $f "\}"
    close $f
    return 1
}

#----------------------------------------------------------------------
#
# loadICU::LoadOverrides --
#
#	Reads the overrides file.
#
#----------------------------------------------------------------------

proc loadICU::LoadOverrides {fileName} {
    variable overrides
    set f [open $fileName r]
    fconfigure $f -encoding utf-8
    set data {}
    foreach line [split [read $f] \n] {
	if {![string match #* [string trimleft $line]]} {
	    append data $line \n
	}
    }
    close $f
    set overrides [dict create {*}$data]
}

#----------------------------------------------------------------------
#
# MAIN PROGRAM
#
#----------------------------------------------------------------------

proc loadICU::Main {argv} {
    variable icuDir
    if {[llength $argv] < 2} {
	puts stderr "usage: [info script] sourceDir destDir ?locale ...?"
	exit 1
    }
    set locales [lassign $argv icuDir msgDir]
    LoadOverrides [file join [file dirname [info script]] loadICU.overrides]
    if {![file exists [file join $icuDir root.txt]]} {
	puts stderr "$icuDir is not an ICU locale data directory"
	exit 1
    }
    if {![llength $locales]} {
	set locales [lmap f [lsort [glob -directory $msgDir *.msg]] {
	    file rootname [file tail $f]
	}]
    }
    set locales [lmap loc $locales {string tolower $loc}]
    set ::loadICU::locales $locales
    foreach loc $locales {
	if {[catch {
	    Generate $loc [file join $msgDir $loc.msg]
	} msg]} {
	    puts stderr "$loc: $msg"
	}
    }
}

if {[info exists argv0] && [file tail $argv0] eq [file tail [info script]]} {
    loadICU::Main $argv
}
