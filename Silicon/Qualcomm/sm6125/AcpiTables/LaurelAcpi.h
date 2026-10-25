// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef LAUREL_ACPI_H
#define LAUREL_ACPI_H
#include <IndustryStandard/Acpi64.h>
#define LAUREL_HEADER(Signature, Type, Revision) \
  { Signature, sizeof(Type), Revision, 0, {'X','I','A','O','M','I'}, \
    SIGNATURE_64('M','I','A','3','6','1','2','5'), 1, SIGNATURE_32('R','N','G','D'), 1 }
#endif
