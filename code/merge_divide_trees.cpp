/*
 * MIT License
 * 
 * Copyright (c) 2017 Andrew Kirmse
 * 
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * 
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

// A tool to load and merge multiple divide tree files

#include "divide_tree.h"
#include "island_tree.h"
#include "ThreadPool.h"

#include "easylogging++.h"
#include "getopt_internal.h"

INITIALIZE_EASYLOGGINGPP

using std::string;
using std::vector;

static void usage() {
  printf("Usage:\n");
  printf("  merge_divide_trees output_file_prefix input_file [...]\n");
  printf("  Input file should have .dvt extension\n");
  printf("  Output file prefix should have no extension\n");
  printf("\n");
  printf("  Options:\n");
  printf("  -f                Finalize output tree: delete all runoffs and then prune\n");
  printf("  -m min_prominence Minimum prominence threshold for output\n");
  printf("                    in same units as divide tree, default = 100\n");
  printf("  -s scale_factor   Scale output elevations by this (e.g. meters to feet), default = 1\n");
  printf("  -t num_threads    Number of threads to use, default = 1\n");
  printf("  -b                Input data is bathymetric (do not use sea level)\n");
  exit(1);
}

static bool writeStringToOutputFile(const string &base, const string &fname, const string &str) {
  string filename = base + fname;
  FILE *file = fopen(filename.c_str(), "wb");
  if (file == nullptr) {
    LOG(ERROR) << "Couldn't open output file " << filename;
    return false;
  }
  bool ok = fwrite(str.data(), 1, str.size(), file) == str.size();
  if (fclose(file) != 0 || !ok) {
    LOG(ERROR) << "Couldn't write output file " << filename;
    return false;
  }
  return true;
}

static bool mergeTrees(DivideTree *tree1, DivideTree *tree2) {
  // Put both trees in same coordinate system, keeping coordinates positive
  const CoordinateSystem &coords1 = tree1->coordinateSystem();
  const CoordinateSystem &coords2 = tree2->coordinateSystem();

  auto newCoords = coords1.mergeWith(coords2);

  if (!tree1->setOrigin(*newCoords) || !tree2->setOrigin(*newCoords)) {
    return false;
  }

  tree1->merge(*tree2);
  
  return true;
}

int main(int argc, char **argv) {
  Elevation minProminence = 100;
  bool finalize = false;
  bool flipElevations = false;
  bool bathymetry = false;
  int numThreads = 1;
  float elevationScale = 1.0f;

  // Parse options
  START_EASYLOGGINGPP(argc, argv);

  int ch;
  string str;
  // Swallow --v that's parsed by the easylogging library
  const struct option long_options[] = {
    {"v", required_argument, nullptr, 0},
    {nullptr, 0, 0, 0},
  };
  while ((ch = getopt_long(argc, argv, "abfm:s:t:", long_options, nullptr)) != -1) {
    switch (ch) {
    case 'a':
      flipElevations = true;
      break;

    case 'b':
      bathymetry = true;
      break;

    case 'f':
      finalize = true;
      break;

    case 'm':
      minProminence = static_cast<Elevation>(atof(optarg));
      break;

    case 's':
      elevationScale = static_cast<Elevation>(atof(optarg));
      break;
      
    case 't':
      numThreads = atoi(optarg);
      break;      
    }
  }
  argc -= optind;
  argv += optind;

  if (argc < 2) {
    usage();
  }

  VLOG(1) << "Using " << numThreads << " threads";
  VLOG(1) << "Using elevation scale " << elevationScale;
  
  // Load all the initial trees
  vector<DivideTree *> trees;
  for (int arg = 1; arg < argc; ++arg) {
    string inputFilename = argv[arg];
    VLOG(1) << "Loading tree from " << inputFilename;
    DivideTree *newTree = DivideTree::readFromFile(inputFilename);
    if (newTree == nullptr) {
      LOG(ERROR) << "Failed to load divide tree from " << inputFilename;
      return 1;
    }
    // If all trees are compatible with the first one, they're compatible with each other
    if (!trees.empty() &&
        !newTree->coordinateSystem().compatibleWith(trees[0]->coordinateSystem())) {
      LOG(ERROR) << "Can't merge " << inputFilename << " with " << argv[1]
                 << " because they have different resolutions or UTM zones";
      return 1;
    }
    trees.push_back(newTree);
  }

  // Merge pairwise, like a binary tree of trees.  This is much faster
  // than merging incrementally into a single tree when the number of trees
  // is large (e.g. 3x faster for all of Australia).
  auto threadPool = std::make_unique<ThreadPool>(numThreads);
  while (trees.size() > 1) {
    vector<std::future<DivideTree *>> results;
    VLOG(1) << "Starting merge pass, # of remaining trees = " << trees.size();
    for (int i = 0; i < (int) trees.size() / 2; ++i) {
      DivideTree *tree1 = trees[2 * i];
      DivideTree *tree2 = trees[2 * i + 1];
      results.push_back(threadPool->enqueue([=] {
            mergeTrees(tree1, tree2);

            // Nuke any basin saddles created during merge
            tree1->compact();

            delete tree2;
            return tree1;
          }));
    }

    vector<DivideTree *> newTrees;
    for (auto && result : results) {
      newTrees.push_back(result.get());
    }
    
    // One leftover tree?
    if (trees.size() % 2 == 1) {
      newTrees.push_back(trees.back());
    }

    trees = newTrees;
  }
    
  DivideTree *divideTree = trees[0];
  
  //
  // Build island tree, compute prominence
  //

  VLOG(1) << "Building prominence island tree";

  IslandTree *unprunedIslandTree = new IslandTree(*divideTree);
  unprunedIslandTree->build(bathymetry);

  if (finalize) {
    divideTree->deleteRunoffs();  // Does not affect island tree
  }
  // TODO: For performance, could prune periodically during a big merge, maybe every N merges
  divideTree->prune(minProminence, *unprunedIslandTree);

  //
  // Write outputs: divide tree, island tree, prominence values
  //
  
  VLOG(1) << "Writing outputs";
  
  // Write .dvt
  string outputFilename = argv[0];
  bool ok = true;
  if (!divideTree->writeToFile(outputFilename + ".dvt")) {
    LOG(ERROR) << "Failed to write merged divide tree to " << outputFilename;
    ok = false;
  }

  // Write KML
  ok = writeStringToOutputFile(outputFilename, "-divide_tree.kml", divideTree->getAsKml()) && ok;

  // Pruning may remove the lowest saddle
  Elevation seaLevel = unprunedIslandTree->seaLevel();
  delete unprunedIslandTree;
  unprunedIslandTree = nullptr;

  // Build new island tree on pruned divide tree to get final prominence values
  IslandTree *prunedIslandTree = new IslandTree(*divideTree);
  prunedIslandTree->build(bathymetry, seaLevel);
  
  // Write final prominence value table
  string filename = outputFilename + ".txt";
  FILE *file = fopen(filename.c_str(), "wb");
  if (file == nullptr) {
    LOG(ERROR) << "Couldn't open output file " << filename;
    return 1;
  }
  const CoordinateSystem &coords = divideTree->coordinateSystem();
  const vector<IslandTree::Node> &nodes = prunedIslandTree->nodes();
  const vector<Peak> &peaks = divideTree->peaks();
  const vector<Saddle> &saddles = divideTree->saddles();
  for (int i = 1; i < (int) nodes.size(); ++i) {
    if (nodes[i].prominence >= minProminence) {
      const Peak &peak = peaks[i - 1];
      LatLng peakpos = coords.getLatLng(peak.location);
      LatLng colpos(0, 0);
      if (nodes[i].keySaddleId != IslandTree::Node::Null) {
        colpos = coords.getLatLng(saddles[nodes[i].keySaddleId - 1].location);
      }

      // Flip elevations (if computing anti-prominence)
      Elevation elevation = peak.elevation;
      if (flipElevations) {
        elevation = -elevation;
      }

      fprintf(file, "%.6f,%.6f,%.2f,%.6f,%.6f,%.2f\n",
              peakpos.latitude(), peakpos.longitude(), elevation * elevationScale,
              colpos.latitude(), colpos.longitude(),
              nodes[i].prominence * elevationScale);
    }
  }
  ok = !ferror(file) && ok;
  if (fclose(file) != 0 || !ok) {
    LOG(ERROR) << "Not all output was written";
    ok = false;
  }

  delete divideTree;
  delete prunedIslandTree;
  
  return ok ? 0 : 1;
}
