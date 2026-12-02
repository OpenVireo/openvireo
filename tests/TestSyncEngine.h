/*
 *  Copyright (C) 2026 Bongani Mbigi
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 or (at your option)
 *  version 3 of the License.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef OPENVIREO_TESTSYNCENGINE_H
#define OPENVIREO_TESTSYNCENGINE_H

#include <QObject>

class TestSyncEngine : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testStateStoreRoundTrip();
    void testFirstSyncUploadsLocalDatabase();
    void testMergesChangesFromBothSides();
    void testUnchangedSyncOnlyChecks();
    void testDownloadsWhenOnlyServerChanged();
    void testRetriesAfterConflict();
    void testGivesUpAfterRepeatedConflicts();
    void testAsksToUnlockWhenKeyDiffers();
    void testBacksOffAfterNetworkError();
    void testCancelStopsTheSync();
    void testMergeWaitsForTheGate();
    void testWaitsWhenEditingStartsWhileOpening();
    void testCancelWhileOpening();
    void testServerCopyBelongsToTheGuiThread();
    void testGenerationRisesOnlyWithChanges();
    void testTwoDevicesSettle();
    void testDetectsServerRevisionGoingBack();
    void testDetectsOlderCopyBehindANewRevision();
    void testDetectsLostDatabase();
    void testReportsEntriesChangedOnBothSides();
    void testFindsDeletedAndEditedEntries();
    void testMergerIgnoresTheGeneration();
    void testCombinesDifferentFieldsChangedOnBothSides();
    void testKeepsAChangeFromASlowClock();
    void testMergesEveryKindOfField();
    void testMergesWithoutABase();
    void testKeepsAnEditFromTheSameSecondAsTheSync();
    void testTakesAnotherDevicesEditFromTheSameSecond();
    void testDeletesAGroupFromTheRecycleBinOnEveryDevice();
    void testKeepsAnEntryEditedAfterADeletionWhateverTheClock();
    void testKeepsADeletedGroupThatGainedAnEntry();
    void testMergesRecycleBinsMadeOnTwoDevices();
    void testKeepsAMoveFromOneDeviceAndAnEditFromAnother();
    void testBringsTogetherCopiesInDifferentGroups();
    void testMeasuresTheClockAgainstTheServer();
    // Account vaults, synced in openvireo-core on its test servers
    void testAccountVaultSyncsInTheCore();
    void testAccountVaultKeepsEditsMadeDuringTheSync();
    void testAccountVaultKeepsDeviceSettingsLocal();
    void testAccountVaultReportsARollback();
    void testAccountVaultReportsALostVault();
};

#endif // OPENVIREO_TESTSYNCENGINE_H
