kis_add_library(kritaviktools MODULE viktools.cpp quick_menu.cpp theme_editor.cpp canvas_guides.cpp)
target_link_libraries(kritaviktools kritaui)
install(TARGETS kritaviktools DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})
install(FILES viktools.action DESTINATION ${KDE_INSTALL_DATADIR}/krita/actions)

kis_add_library(kritacanvaspalettedocker MODULE canvas_palette_docker.cpp)
target_link_libraries(kritacanvaspalettedocker kritaui)
install(TARGETS kritacanvaspalettedocker DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})
