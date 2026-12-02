/* Known-answer QR symbols for test_qr.c, so the encoder has an outside
 * check where CoreImage and the Python `qrcode` package aren't installed.
 * Drawn by the Python `qrcode` package (8.2) for these segments, version,
 * level and mask (the mask our encoder picks, checked there by penalty);
 * rows top to bottom, each row's modules left to right as bits, most
 * significant first, padded to whole bytes, 1 = dark. Our own file. */
struct qr_golden { int version, ecc, mask, mode; const char *data; const char *rows; };
static const struct qr_golden qr_golden[] = {
    { 1, QR_ECC_M, 0, QR_MODE_NUMERIC, "01234567",
      "fe3bf882e208ba62e8ba5ae8badae8821208feabf8000000aa2890d0b5101bb770cd5d90"
      "27770800a210fe0888822258baeae8ba5570bad728821dc0fe9728"
    },
    { 7, QR_ECC_L, 4, QR_MODE_ALNUM, "C2O PANIC TEST 7",
      "feaa26f50bf882f133225208baf3999b52e8bab6c6c65ae8ba466fecbae882e128bbc208"
      "feaaaaaaabf8004b88fd1000ce302fdfb97820bfe18aed4813f9330060600884666c16b0"
      "03ee4cc62c30202bb9937108c3c93319f9a0d554660a6930ab8f4ca04e18a8d23ef517a0"
      "a6bec4ddb88864b3999b69c06fc93fb9dff0388668ec88b8aadedac43ad8189b98fd18a8"
      "9fb83fdfbf8095cff10aebd003613100797845547cec1430671e464620b8b58bb9136c08"
      "22612e19f7e0fd74630a7890372f51a05938e4723cf514300afece5da680796b831b79c0"
      "9b093fb9dff0009678ec88b8fe5ecac42ad882cb98fd08e8baf82fdfbf80ba6ff18affd8"
      "ba613b0074608294616c01a8fede43462b38"
    },
    { 10, QR_ECC_M, 2, QR_MODE_BYTE, "https://getc2o.com/panic#1.0123",
      "fe02157bd8333f808207c40a0d652080bac73904294b2e80ba882dd1f0812e80baf568be"
      "a5dd2e8082ced3a3d2be2080feaaaaaaaaaabf8000b2fea350310000be0a5afe0d63be00"
      "d946a565503085004a195c320d67d00071ce21724f42f5004309ad8f929eaa004567689a"
      "c7cb7a803b06d3cff0bc0f007966fe8558d503800b0ac8d00c01f780ed22b76558f48500"
      "7a1b80320c81f0006dee4773af42ed005a62258e729e22005cb1fe9aa7cbf000ff5e33ce"
      "50bd138088afea85582d06804a828cd00d71d580ad62bb655c2c85003fe5a87e0b61f800"
      "a8a6572227408d006acd55ebea98aa00189b0ee2b7c88a003fc975bfc8baff8049bfec93"
      "38345280af0a08926d61f780497e5f2f58352d005e7aaa1a2d617800cd6fd76e2fa28c00"
      "0e0bdde5f35e020028d918d0a66ad20027ea39a5d09c87806cfe2a93d8345280b7000a92"
      "0d61b780451e7f2f58352f00fe32761a0d619a0015277d6e2f5baf008fe38de5f2860c00"
      "2d5950d0a5db4200a64c49a5d2a59780f97a7a9340304280022de2be1d65ff8000b66723"
      "58308d00fe27d86a0567a80082b1d9224f438d00baf50bbfd29ffa00badc54d2c7cbf200"
      "ba8e49efb0bcae00827bfebb59d5fa00feee64ee0c408f00"
    },
};
