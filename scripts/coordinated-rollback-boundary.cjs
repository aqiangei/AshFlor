'use strict';

// Once opening is possible, the retiring snapshot may already be stale.
function mustKeepNewestSave({mayHaveOpened,commit,engaged,abort}) {
  return mayHaveOpened || commit || (engaged && !abort);
}
module.exports={mustKeepNewestSave};
