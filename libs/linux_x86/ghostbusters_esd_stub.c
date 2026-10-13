/* Ghostbusters v01.17 has DT_NEEDED libesd.so.0 but imports no ESD symbols.
 * A dependency-only library, in the Ghostbusters image's lib/ (beside
 * libcsv.so, from TeknoParrot's ElfLdr2/libs, which provides csv_write2).
 * Build: i686-buildroot-linux-gnu-gcc -shared -fPIC -Wl,-soname,libesd.so.0 ghostbusters_esd_stub.c -o libesd.so.0
 */
