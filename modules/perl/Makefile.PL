use 5.006;
use ExtUtils::MakeMaker;

if (eval { require Devel::PPPort; 1 }) {
    Devel::PPPort::WriteFile();
} else {
    warn "Warning: Devel::PPPort is not installed, compilation might fail if ppport.h is missing.\n";
}

WriteMakefile(
    NAME              => 'bsdiskinfo',
    VERSION_FROM      => 'lib/bsdiskinfo.pm', # finds $VERSION
    PREREQ_PM         => {}, # e.g., Module::Name => 1.1
    ABSTRACT_FROM     => 'lib/bsdiskinfo.pm', # retrieve abstract from module
    AUTHOR            => 'Sergey Kiselev <root@dc365.ru>',
    LICENSE           => 'bsd',
    LIBS              => ['-L../.. -lbsdiskinfo -lcam'], # Link against our core engine
    DEFINE            => '', # e.g., '-DHAVE_SOMETHING'
    INC               => '-I. -I../../include', # Find public C headers
    OBJECT            => '$(O_FILES)', # link all the C files too
    # Ensure runtime loader (rtld) can find libbsdiskinfo.so during tests
    dynamic_lib       => { OTHERLDFLAGS => '-Wl,-rpath,/usr/local/lib:../..' },
	LDDLFLAGS         => '-shared -L/usr/local/lib -L../.. -lbsdiskinfo -lcam -Wl,-rpath,/usr/local/lib:../..',
);

