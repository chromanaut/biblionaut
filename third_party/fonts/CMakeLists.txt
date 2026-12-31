# The font files of the presets (tools/font/presets): the typefaces from
# which a fonts image can be made without anyone supplying fonts of their
# own. Each is under the SIL Open Font License 1.1, and THIRD_PARTY.md lists
# what that license requires of a firmware distributed with an image made
# from them. So the build also downloads each typeface's license file, with
# its copyright notice, for the notices that go with an image.
#
# None of them is in this repository, and the build downloads none of them
# when it is configured. It downloads a file when it builds something that
# needs the file (the `fonts` target, tools/font/CMakeLists.txt). It
# downloads the file from its typeface's own repository at the named commit,
# into the downloads folder that every build of the checkout shares
# (cmake/BnDownload.cmake), and checks it against its hash.
#
# BN_FONTS_DIR is the folder that the build copies them to, with each family
# in its own subfolder. Another build can point BN_FONTS_DIR at the folder
# of a build that already has them.
#
# This directory gives whoever adds it two lists for each family below, of
# the files as they are once downloaded: its font files,
# BN_FONT_FILES_<family>, and its license files, BN_FONT_LICENSES_<family>.
#
# To move a family to another commit: change the commit and the hashes of
# its files together. The hashes are the SHA-256 of the files as they are
# at that commit.
include(BnDownload)
set(BN_FONTS_DIR "${CMAKE_BINARY_DIR}/_deps/fonts" CACHE PATH "The folder the presets' font files are copied to")

# Has the build copy one file to BN_FONTS_DIR/`file` when something needs it,
# and adds it to the list `list`.
function(bn_font_download list file url hash)
  set(path "${BN_FONTS_DIR}/${file}")
  add_custom_command(
    OUTPUT "${path}"
    COMMAND ${CMAKE_COMMAND} "-DURL=${url}" "-DOUT=${path}" "-DHASH=${hash}" "-DBN_DOWNLOADS=${BN_DOWNLOADS}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/fetch.cmake"
    DEPENDS "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/fetch.cmake" "${BN_ROOT}/cmake/BnDownload.cmake"
    COMMENT "Downloading ${file}"
    VERBATIM)
  set(files ${${list}})
  list(APPEND files "${path}")
  set(${list} "${files}" PARENT_SCOPE)
endfunction()

# Adds a font file of `family`.
macro(bn_font_file family url hash)
  get_filename_component(bn_font_name "${url}" NAME)
  bn_font_download(BN_FONT_FILES_${family} "${family}/${bn_font_name}" "${url}" ${hash})
endmacro()

# Adds a license file of `family`, which the build names `name`.
macro(bn_font_license family name url hash)
  bn_font_download(BN_FONT_LICENSES_${family} "${family}/${name}" "${url}" ${hash})
endmacro()

# Noto Serif, Noto Sans and Noto Sans Mono; and Noto Sans Math, Noto Sans
# Symbols and Noto Sans Symbols 2, the fallback for symbols
# (tools/font/presets/symbols.preset).
set(bn_noto_url "https://raw.githubusercontent.com/notofonts/notofonts.github.io/d14cc173a70dc57962ed2d4ad278fc9df83bf9f3")
bn_font_file(noto "${bn_noto_url}/fonts/NotoSerif/unhinted/ttf/NotoSerif-Regular.ttf"
             a15cfbbc1539d707115111d672d590a3d70d4f74b4c0a315956da20ae19a14e1)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSerif/unhinted/ttf/NotoSerif-Italic.ttf"
             c4b3c971741ecdb40f5a443bce754e8fe91efe761b6ea10c92be7c3597cdadc4)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSerif/unhinted/ttf/NotoSerif-Bold.ttf"
             24ad531e6b05ddad8c3d89572d2c93eb86a6b74e652ce7ee3c3e171de68e84c3)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSerif/unhinted/ttf/NotoSerif-BoldItalic.ttf"
             1bc4f86502eaa368718f6192bee022ea9a703d5af1c18b7d291212657b63074a)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSans/unhinted/ttf/NotoSans-Regular.ttf"
             f3961a9cde016d41a4879aecda1474d3a36d6bf54fa0e4643de029cc2248b0e8)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSans/unhinted/ttf/NotoSans-Italic.ttf"
             678288f868807d4d64a6f3b51466871d117d915780381ce9d0ed4b3bcbd06d37)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSans/unhinted/ttf/NotoSans-Bold.ttf"
             87cb2d84472a7d66da659ee47b6cdb9552326e8c128245231f191b6ac72529d9)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSans/unhinted/ttf/NotoSans-BoldItalic.ttf"
             3d367743f371f28671d2764e911a53d7c20ec9b6aa8791d059e7090389fc52a5)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansMono/unhinted/ttf/NotoSansMono-Regular.ttf"
             87f8ce0522a6c99b743ee5fc75b4073cfdd575639119672828b7b9944b65b4f4)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansMono/unhinted/ttf/NotoSansMono-Bold.ttf"
             1100772b2f79c102402a1011df5e2226517d0f40ac553a25fb12fdbad8c11b85)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansMath/unhinted/ttf/NotoSansMath-Regular.ttf"
             b127e84699212b6b2ef50aff58e0ebebeec04ffe6db1b9eb9e209c8c3d97b4aa)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansSymbols/unhinted/ttf/NotoSansSymbols-Regular.ttf"
             6eea9cb4cd39269ea9f95ba5c2735f80ae74049dfc9e1a7c932a5cfc8f0c3030)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansSymbols2/unhinted/ttf/NotoSansSymbols2-Regular.ttf"
             c4a0a80f0041ce4be81e2478faad22776d23edb98ae3f0d19bd37044820ecf9d)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansHebrew/unhinted/ttf/NotoSansHebrew-Regular.ttf"
             04272f5600d0ec816d31d0df73b23aa8d3501ea359ebe820da31c11ffcf00853)
bn_font_file(noto "${bn_noto_url}/fonts/NotoNaskhArabic/unhinted/ttf/NotoNaskhArabic-Regular.ttf"
             c34fdbd98af4dbc45ca192a23d2eeb77032add83086f5fe32957d23b3f36b221)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansDevanagari/unhinted/ttf/NotoSansDevanagari-Regular.ttf"
             9c7d935139ea6a1e6ad9dbac4f6d27ece1e04bca8123c8888d00a0f9df4724cd)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansBengali/unhinted/ttf/NotoSansBengali-Regular.ttf"
             5dceda02816fece18ea6796f474f5d3170f1d862f21b1e809cdc94b1caa4b6ec)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansGurmukhi/unhinted/ttf/NotoSansGurmukhi-Regular.ttf"
             2454c944fda799d2861f11c03e492c453e33083dd1e8d99bd6baac8de71ad0f0)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansGujarati/unhinted/ttf/NotoSansGujarati-Regular.ttf"
             18727143b8eadade0a59dca80959ef784bf8d55e07285d1b4096594dbf829f0a)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansTamil/unhinted/ttf/NotoSansTamil-Regular.ttf"
             6634d9cc97a726e670df41281dd32b167a6b9b71f2036e19671ff08fdde0c292)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansTelugu/unhinted/ttf/NotoSansTelugu-Regular.ttf"
             dcb86a5da09365a2d73d725e429403dca988e6d50c1b1d564579a25dbc18bd29)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansKannada/unhinted/ttf/NotoSansKannada-Regular.ttf"
             2870274619c2a4abe5d6b11fcb7c4a372eba765b6b7881d459b0eb0a609a68eb)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansMalayalam/unhinted/ttf/NotoSansMalayalam-Regular.ttf"
             cc39bb1f7d63b582a2aec1abf2469a43b805a3523a27e0a0eee8cd32702541d5)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansThai/unhinted/ttf/NotoSansThai-Regular.ttf"
             d4303fe9c63ebb72759ca8b6d2040c8ae81689f7d08d7b91c656154382b49313)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansLao/unhinted/ttf/NotoSansLao-Regular.ttf"
             d3976b0ac08702c54999ff42eae295d1597fd73b44e0c57d7f4917524e18afbe)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansKhmer/unhinted/ttf/NotoSansKhmer-Regular.ttf"
             60c10dbfae33a44f1897cd939789bd173aedb7c7dc0a9af389a737e33cb7e548)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansArmenian/unhinted/ttf/NotoSansArmenian-Regular.ttf"
             73bde9f3c63aa5ed39236e8a2837224605210a98b54d65724676c0119fcaa24c)
bn_font_file(noto "${bn_noto_url}/fonts/NotoSansGeorgian/unhinted/ttf/NotoSansGeorgian-Regular.ttf"
             f4b229b126859725b75031dd8c051335d20c85e4eb6d525af28f3e83e471baa4)
bn_font_license(noto noto-license.txt "${bn_noto_url}/fonts/LICENSE"
                f2095b08bed08b23a6fe26112fcd679a2bee3f002eef077eb05d215ed1051bd8)

# IBM Plex Serif, Sans and Mono.
set(bn_plex_url "https://raw.githubusercontent.com/IBM/plex/ba3013d72a8419a22c758cc51c44e04ac7ea565b")
bn_font_file(plex "${bn_plex_url}/packages/plex-serif/fonts/complete/ttf/IBMPlexSerif-Regular.ttf"
             6c490ccd38e856c674e0d163f3f40742a75058b7b935998dbfbc1745ba54e474)
bn_font_file(plex "${bn_plex_url}/packages/plex-serif/fonts/complete/ttf/IBMPlexSerif-Italic.ttf"
             d28aa63cf618439712d6b459c5649af1d6d789cb911994f2357f1ce44128f163)
bn_font_file(plex "${bn_plex_url}/packages/plex-serif/fonts/complete/ttf/IBMPlexSerif-Bold.ttf"
             5fa66833dc80adb6252c793adb555716ec10833d2b1e5b0235b68c72cd69adf0)
bn_font_file(plex "${bn_plex_url}/packages/plex-serif/fonts/complete/ttf/IBMPlexSerif-BoldItalic.ttf"
             e33c9d0a692bb26c9c1ece4a35fd2a351317f5a60009d0e9945ae30d0297bf42)
bn_font_file(plex "${bn_plex_url}/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-Regular.ttf"
             b47ebd72b5ce53b60f909033ff84d6fc12358cc147e2981f8c321ad3f36246b6)
bn_font_file(plex "${bn_plex_url}/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-Italic.ttf"
             fbcfd6c96fb6188d3d65498e6f8e9719c2a3c0c2932e09255b01bd6d7c78ca12)
bn_font_file(plex "${bn_plex_url}/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-Bold.ttf"
             22f59d358e8b9b9fb38ac6ee26a7ea7263ffa1c89a9056c101acff5add91f5d6)
bn_font_file(plex "${bn_plex_url}/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-BoldItalic.ttf"
             701f8c2227fac11c2b010196b205307c30d7bd582b91a806461e7e963656cbe0)
bn_font_file(plex "${bn_plex_url}/packages/plex-mono/fonts/complete/ttf/IBMPlexMono-Regular.ttf"
             7c6fbddca4b700be918f5f6183d9bd4464fa427fe435f0b480d77fe2bb8c5a43)
bn_font_file(plex "${bn_plex_url}/packages/plex-mono/fonts/complete/ttf/IBMPlexMono-Bold.ttf"
             74e5eedcfa4596497d34e19023cabdabd3a8c852b903007a5654a59591a72ffb)
bn_font_license(plex plex-license.txt "${bn_plex_url}/LICENSE.txt"
                7e6b2818edbd8f6a01ae80641cc8f16a51080d08fb4e532be3a0b6f74adb07da)

# Source Serif 4, Source Sans 3 and Source Code Pro.
set(bn_source_serif_url "https://raw.githubusercontent.com/adobe-fonts/source-serif/80d3f8894c09c937bebfa9011247d2e1c79fd6f4")
bn_font_file(source "${bn_source_serif_url}/TTF/SourceSerif4-Regular.ttf"
             e5a4ee6a3d87bb9024796be390c6771e2a0eb1883dae25effaf57ca01668e24b)
bn_font_file(source "${bn_source_serif_url}/TTF/SourceSerif4-It.ttf"
             9d2950a8f1da66e21502c35d646a1d2148e79f9ea43fd2158cf02f5232e7f430)
bn_font_file(source "${bn_source_serif_url}/TTF/SourceSerif4-Bold.ttf"
             7cf4f4e1ad74f45058d5bc61716b82560442fbdcd9d3654d2dea96bf6c683d86)
bn_font_file(source "${bn_source_serif_url}/TTF/SourceSerif4-BoldIt.ttf"
             7b215b37f8873f5579f3f8d2ded3ca7c588e2f435cd996605ebfc5befe2cd5eb)
set(bn_source_sans_url "https://raw.githubusercontent.com/adobe-fonts/source-sans/87b37a2daaed80fcb8e8ccb0085c4d72ddade12e")
bn_font_file(source "${bn_source_sans_url}/TTF/SourceSans3-Regular.ttf"
             4644c81b86ec9caaa76b634889968ed3c4f4f52f054855933acc7c2b21e53b0f)
bn_font_file(source "${bn_source_sans_url}/TTF/SourceSans3-It.ttf"
             192afd78f0f54a3c69eaf02d43f4d9a821e9d6110e41d3d25d61a7385cd580e4)
bn_font_file(source "${bn_source_sans_url}/TTF/SourceSans3-Bold.ttf"
             9214b9d95e4231c609802815c2646c98174e2102d0d37f88978a7f8e71006e6a)
bn_font_file(source "${bn_source_sans_url}/TTF/SourceSans3-BoldIt.ttf"
             7978291fc1bf314db887e0366853b33c5cf2e964c7b95cfb9ce403a6ec46a842)
set(bn_source_code_url "https://raw.githubusercontent.com/adobe-fonts/source-code-pro/803b7e23ec97ae58b6232ea76519a76d428ba268")
bn_font_file(source "${bn_source_code_url}/TTF/SourceCodePro-Regular.ttf"
             74bd80d3e42a08517cd7e1108ba3d86f2da29ac0f3065be95e0357956ab9db37)
bn_font_file(source "${bn_source_code_url}/TTF/SourceCodePro-Bold.ttf"
             b2095e0d657e6d28dc32444a9dacabab0c9241d0bf39d96371756cc9bdbc3a5f)
bn_font_license(source source-serif-license.txt "${bn_source_serif_url}/LICENSE.md"
                c21d7293d87b6d7ab1d0229a2f55b77f33a7613a6a4e66f6693d68d7d8d09464)
bn_font_license(source source-sans-license.txt "${bn_source_sans_url}/LICENSE.md"
                56af9b9c6715597e458284a474dc118a50a4150e9d547c70f7b4a33c3e6a9328)
bn_font_license(source source-code-license.txt "${bn_source_code_url}/LICENSE.md"
                7c940e28a5388e9bba866cf0e408edda45fe0899ba98665b8f6ab31dc5e4b8ff)

# Courier Prime.
set(bn_courier_url "https://raw.githubusercontent.com/quoteunquoteapps/CourierPrime/7fd585a2dd4c1612c79b3308e300923d1c13df93")
bn_font_file(courier-prime "${bn_courier_url}/fonts/ttf/CourierPrime-Regular.ttf"
             72f793376f8e2841656bf21d77a5de010f2929bd6956a22ee848ad0c7eb978af)
bn_font_file(courier-prime "${bn_courier_url}/fonts/ttf/CourierPrime-Bold.ttf"
             ff1f38786c849d1c41fa8e447960abdb2bd75fdfb0cfcdeb524fad65a5af3638)
bn_font_license(courier-prime courier-prime-license.txt "${bn_courier_url}/OFL.txt"
                9a755af092b494944c99f471be6fddd19b006a448fefdc4717e4ee0aa09a97b0)

# Barlow supplies only the interface of the optional built-in font pack.
set(bn_barlow_url "https://raw.githubusercontent.com/google/fonts/6d63f9ffb47704699f74fed2aa77f378bd908081/ofl/barlow")
bn_font_file(barlow "${bn_barlow_url}/Barlow-Regular.ttf"
             95aa02c7c43096e0dd44d787ba6216864a67157e402adab59b35572e0c1577ea)
bn_font_file(barlow "${bn_barlow_url}/Barlow-Bold.ttf"
             84e6a4d61e7c3e21f3c50ea6a4f7e5303a3467864c038be6ea3759bab8d547f9)
bn_font_file(barlow "${bn_barlow_url}/Barlow-Italic.ttf"
             70cf45c354af39e55082fd506e748cc6a0a1812949875f99ded3f76bf691e4ca)
bn_font_license(barlow barlow-license.txt "${bn_barlow_url}/OFL.txt"
                186d750eb496a4c17a76385f82be6aea2ac1cf2de074a811d63786cf374ea73f)

# Defines a target for each family (bn_font_files_noto and so on), so that
# the downloads above are part of the build, and passes the lists to
# whoever added this directory.
foreach(family noto plex source courier-prime barlow)
  add_custom_target(bn_font_files_${family} DEPENDS ${BN_FONT_FILES_${family}} ${BN_FONT_LICENSES_${family}})
  set(BN_FONT_FILES_${family} "${BN_FONT_FILES_${family}}" PARENT_SCOPE)
  set(BN_FONT_LICENSES_${family} "${BN_FONT_LICENSES_${family}}" PARENT_SCOPE)
endforeach()

# The tests check how bn-font reads kerning on two real fonts that kern:
# Noto Serif Italic, which kerns Greek with different lookups from Latin,
# and Noto Sans Regular, which has a rule that an image cannot hold. They
# also check a fallback that draws from two files, Noto Sans Regular and
# Courier Prime. The X4 paragraph comparison uses Noto Serif Regular.
set(BN_FONT_FILES_TESTS "${BN_FONTS_DIR}/noto/NotoSerif-Italic.ttf" "${BN_FONTS_DIR}/noto/NotoSans-Regular.ttf"
    "${BN_FONTS_DIR}/noto/NotoSerif-Regular.ttf")
set(BN_FONT_FILES_TESTS "${BN_FONT_FILES_TESTS}" PARENT_SCOPE)
if(BN_BUILD_TESTS)
  add_custom_target(bn_font_files_tests ALL DEPENDS ${BN_FONT_FILES_TESTS})
endif()
