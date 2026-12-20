# Modos de qualidade

Os modos ficam em F1 > Graphics (PC) e em Gráficos > Perfil (Android). Mudar qualquer opção sozinha mostra
"Personalizado". Tudo muda na hora e nenhum modo muda os shaders, então os pacotes de shaders e pipelines servem a todos.

| | Super leve | Equilibrado | Original | Bonito |
|---|---|---|---|---|
| Resolução interna | 0,5x (360p) | 1x (Android: 0,75x) | 1x (720p) | 1,5x (1080p) |
| Quadros | 30 | 60 | 60 | 120 gerados |
| Sombras projetadas | não | sim | sim | sim |
| Texturas | um quarto | completas | completas | completas, anisotrópico 16x |
| Modelos 3D | mínimo | reduzido | completos | completos |
| Brilho das luzes | não | sim | sim | sim |
| Desfoque do fundo | não | não | sim | sim |
| Suavização do jogo | não | sim | sim | sim |

Luzes locais e partículas têm chave própria, mas nenhum modo as desliga: fases escuras e bolas de fogo dependem delas.

## Pela linha de comando

`WWHD_QUALITY=superlight|balanced|original|beautiful`. Uma variável solta vale mais que o modo:
`WWHD_TEXTURES=0..3`, `WWHD_POLYGONS=0..2`, `WWHD_BLOOM`, `WWHD_DOF`, `WWHD_GAME_AA`, `WWHD_LOCAL_LIGHTS`,
`WWHD_PARTICLES` (0 ou 1).

## Como funciona

- **Modelos** (`runtime/src/gfx/vulkan/mesh_lod.cpp`): o jogo não traz versões simples dos modelos. Uma thread faz uma lista
  de índices menor com o meshoptimizer na primeira vez que o modelo aparece; até lá ele é desenhado inteiro. As cores
  pintadas nos vértices contam no erro, e o chão que tem um desenho por cima (grama, terra) fica inteiro.
- **Texturas**: o sampler pula os primeiros níveis de mipmap. Texturas sem mipmap (placar, menus) não mudam.
- **Efeitos** (`quality.cpp`, `leaves_out`): os passos são reconhecidos pelo formato e tamanho do alvo, iguais em todas as fases.
- **120 quadros**: `docs/sm3dw-120fps.md`. A lógica continua a 60.

## Medido (20/12/2026)

Fase 1-1, mesmos 300 quadros da mesma rota, sem limite de quadros, Intel UHD integrada, nada mais rodando. Mediana de três
rodadas alternadas, em ms por quadro:

| Caso | Quadro | GPU | CPU da thread de desenho |
|---|---|---|---|
| Original, build comum | 13,32 | 13,20 | 2,84 |
| Original, build com perfil (PGO) | 13,29 | 13,15 | 2,67 |
| Equilibrado | 12,49 | 12,35 | 2,78 |
| Super leve | 4,00 | 3,92 | 2,31 |
| Bonito (sem quadros gerados) | 27,67 | 27,48 | 2,86 |

O Super leve é 3,3 vezes mais leve. O PGO tira 6% da CPU do desenho e não muda o total aqui, porque a GPU é o limite (o build
com perfil também tem a espera das threads do jogo, que o comum não tem). Nada disto foi medido em celular nem na NVIDIA.
Para repetir: `WWHD_BENCH=circus` com `WWHD_BENCH_CAP_STAGE=2`; sem isso a tela vermelha de entrada pode ser medida no lugar da fase.
