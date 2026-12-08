// SPDX-License-Identifier: BSD-2-Clause-Patent
    oneof varid = RVA23U64_VARID,
      prompt = STRING_TOKEN(STR_RVA23),
      help = STRING_TOKEN(STR_RVA23_HELP),
      flags = RESET_REQUIRED,
      option text = STRING_TOKEN(STR_DISABLED), value = 0, flags = DEFAULT | MANUFACTURING;
      option text = STRING_TOKEN(STR_EMULATE), value = 1, flags = 0;
      option text = STRING_TOKEN(STR_REPORT), value = 2, flags = 0;
    endoneof;
