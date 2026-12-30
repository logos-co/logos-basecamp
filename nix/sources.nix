# What each part of Basecamp is built from [G1481], and the tests that build from its sources: the files that are listed here and
# no others, so that a commit which touches only tests, docs or CI builds no part again. A folder that is listed and not there
# stops the evaluation, and a file of a folder that is not listed stops the build, since the CMake files name each source.
{ lib }:

let
  of = files: lib.fileset.toSource { root = ../.; fileset = lib.fileset.unions files; };
  # app/utils/CatalogueKey.cmake reads both.
  catalogueKeys = [ ./catalogue/key.pub ./catalogue/test.pub ];
in
{
  mainUI = of [ ../src ../app/interfaces ];
  launcher = of [ ../launcher ../app/lcn ../app/interfaces ];
  notice = of [ ../launcher/notice ];
  shell = of ([ ../shell ../app ../contracts/generated ] ++ catalogueKeys);
  # The whole app as one program: Stage 2, the mock and the inspector.
  app = of ([ ../app ../mock ] ++ catalogueKeys);

  # Whole folders, since some tests look through them for what may not be there. Without the steps that are run on a package: their
  # checks take them from their own folders.
  tests = of ([ ../app ../contracts ../launcher ../mock ../qt-ios ../shell ../src ] ++ catalogueKeys ++ [
    (lib.fileset.difference ../tests (lib.fileset.unions [ ../tests/b1/intents_e2e ../tests/b1/launcher_end ../tests/windows ]))
  ]);
  contracts = of [ ../contracts ../scripts/regen-contracts.sh ];
}
