# radioberry-diag: na een geslaagde compile de .rbf met de juiste naam in
# rbtest/images/ zetten. Werkt zowel vanuit de Quartus-GUI als met make.
# Aangeroepen via POST_FLOW_SCRIPT_FILE in de .qsf; de werkmap is dan de
# variantmap (variants/rbdiag_cl016 of variants/rbdiag_cl025).

set dir [file tail [pwd]]
if {![regexp {rbdiag_(cl0[0-9][0-9])} $dir -> variant]} {
    puts "copy_rbf: onbekende variantmap '$dir', niets gekopieerd"
    return
}

set src [file join build rbdiag.rbf]
set dst_dir [file join .. .. .. rbtest images]
set dst [file join $dst_dir "rbdiag_${variant}.rbf"]

if {[file exists $src]} {
    file mkdir $dst_dir
    file copy -force $src $dst
    puts "copy_rbf: $src -> $dst"
} else {
    puts "copy_rbf: $src niet gevonden, niets gekopieerd"
}
