/* XOReader: with XO_EXTERNAL_EXPAT the host firmware (CrossPoint) supplies
 * expat; compiling a second copy would duplicate the XML_* symbols. */
#ifndef XO_EXTERNAL_EXPAT
/* xmltok.c internally #includes xmltok_ns.c and xmltok_impl.c; those files
 * must not be compiled as separate translation units. */
#include "../../third_party/expat/xmltok.c"
#endif
