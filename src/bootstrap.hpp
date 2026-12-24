#pragma once

const Impl::String bootstrap = R"(
// clang-format off
const { esmLoader } = require("internal/process/esm_loader");
const path = require("path");
const dns = require('dns');
const url = require("url");
const util = require("util");
const EventEmitter = require('events');

const inspector = require("inspector");
const hitchLogConfig = __internal_hitchLogConfig ?? {};

// Route Node diagnostics through the open.mp logger. Embedded Node stdout and
// stderr are not guaranteed to be visible in the server console.
__internal_omp.log = (...args) => {
  __internal_ompLogBridge(util.format(...args));
}

function formatError(error) {
  if (error && error.stack) {
    return `${error.stack}`;
  }
  if (error && error.message) {
    return `${error.message}`;
  }
  return util.format(error);
}

function reportRuntimeIssue(level, error, context = "") {
  const contextSuffix = context ? ` ${context}` : "";
  __internal_omp.log(
    `[omp-node][${level}] resource=${__internal_resource.name}${contextSuffix}\n${formatError(error)}`
  );
}

console.warn = (...args) => {
  __internal_omp.log(
    `[omp-node][warning] resource=${__internal_resource.name} ${util.format(...args)}`
  );
}

console.error = (...args) => {
  __internal_omp.log(
    `[omp-node][error] resource=${__internal_resource.name} ${util.format(...args)}`
  );
}

function shouldIgnoreSlowJsEvent(name) {
  return name.endsWith("PoolEntryCreate") || name.endsWith("PoolEntryDestroy");
}

__internal_omp.eventEmitter_raw = new EventEmitter();
__internal_omp.eventEmitter = new EventEmitter();

async function __internal_globalEventHandler(name, badRet, ...args)
{
  const eventStart = Date.now();
  let listeners = __internal_omp.eventEmitter_raw.listeners(name);
  let noBadRet = false;

  if (listeners.length < 1 && name != "resourceStart") {
    listeners = __internal_omp.eventEmitter.listeners(name);
    noBadRet = true;
  }

  let result = true;
  try {
    for (let i = 0; i < listeners.length; i++) {
      const listener = listeners[i];
      try {
        const listenerStart = Date.now();
        const listenerResult = noBadRet ? listener(...args) : listener(badRet, ...args);
        const isPromise = listenerResult instanceof Promise;
        
        if (isPromise) {
          try {
            result = await listenerResult;
          } catch (promiseError) {
            reportRuntimeIssue(
              "listener-rejection",
              promiseError,
              `event=${name} listener=${listener.name || "<anonymous>"} listener_index=${i}`
            );
            result = true;
          }
        } else {
          result = listenerResult;
        }

        const listenerDuration = Date.now() - listenerStart;
        if (
          hitchLogConfig.enabled &&
          !shouldIgnoreSlowJsEvent(name) &&
          listenerDuration >= (hitchLogConfig.listenerWarnMs ?? 50)
        ) {
          __internal_omp.log(
            `[omp-node][js-listener-slow] resource=${__internal_resource.name} event=${name} listener=${listener.name || "<anonymous>"} duration_ms=${listenerDuration} promise=${isPromise} listener_index=${i} listener_count=${listeners.length}`
          );
        }
      } catch (listenerError) {
        throw listenerError;
      }
      
      if (typeof result === "boolean" || typeof result === "number") {
        switch (badRet) {
          case 1:
            if (!result) {
              return false;
            }
            break;
          case 2:
            if (result) {
              return true;
            }
            break;
          case 0:
          default:
            break;
        }
      }
    }
  } catch (e) {
    reportRuntimeIssue("listener-error", e, `event=${name}`);
  }

  const totalDuration = Date.now() - eventStart;
  if (
    hitchLogConfig.enabled &&
    !shouldIgnoreSlowJsEvent(name) &&
    totalDuration >= (hitchLogConfig.listenerWarnMs ?? 50)
  ) {
    __internal_omp.log(
      `[omp-node][js-event-slow] resource=${__internal_resource.name} event=${name} duration_ms=${totalDuration} listener_count=${listeners.length}`
    );
  }

  return result;
}

function addListener(name, callback) {
  if (callback && name.length) {
    __internal_omp.eventEmitter.addListener(name, callback);
  }
}

function removeListener(name, callback) {
  if (callback && name.length) {
    __internal_omp.eventEmitter.removeListener(name, callback);
  }
}

function removeAllListeners(name, callback) {
  if (callback && name.length) {
    __internal_omp.eventEmitter.removeAllListeners(name);
  }
}

async function dispatchTypedEvent(name, badRet, ...args) {
  let result = true;
  const listeners = __internal_omp.eventEmitter.listeners(name);
  for (const listener of listeners) {
    result = await listener(...args);
    if ((badRet === 1 && !result) || (badRet === 2 && result)) {
      return result;
    }
  }
  return result;
}

function patchIncorrectEventCasts() {
  const rawEmitter = __internal_omp.eventEmitter_raw;
  const createObject = rawEmitter.listeners("objectPoolEntryCreate")[0];
  const createPlayerObject = rawEmitter.listeners("playerObjectPoolEntryCreate")[0];
  const createTextDraw = rawEmitter.listeners("textdrawPoolEntryCreate")[0];
  const createPlayerTextDraw = rawEmitter.listeners("playerTextDrawPoolEntryCreate")[0];

  function ensurePlayerEntityPool(collection, owner) {
    const ownerId = owner.getID();
    let pool = collection.at(ownerId);
    if (pool) {
      return pool;
    }

    const entries = new Map();
    const entityPtrs = new Map();
    pool = {
      player: owner,
      at(id) {
        const pointer = entityPtrs.get(id);
        return pointer === undefined ? undefined : entries.get(pointer);
      },
      get(pointer) {
        return entries.get(pointer);
      },
      all() {
        return Array.from(entries.values());
      },
      forEach(callback) {
        entries.forEach((entity, pointer) => callback(entity, pointer));
      },
      add_INTERNAL_UNSAFE(entity) {
        if (entity) {
          entityPtrs.set(entity.getID(), entity.getPtr());
          entries.set(entity.getPtr(), entity);
        }
      },
      remove_INTERNAL_UNSAFE(entity) {
        if (entity) {
          entityPtrs.delete(entity.getID());
          entries.delete(entity.getPtr());
        }
      },
      entries_INTERNAL_UNSAFE() {
        return entries;
      },
      ids_INTERNAL_UNSAFE() {
        return entityPtrs;
      }
    };
    collection.entries_INTERNAL_UNSAFE().set(ownerId, pool);
    return pool;
  }

  async function resolveObject(objectId) {
    if (!createObject) {
      return;
    }
    await createObject(0, objectId);
    return __omp.objects.at(objectId);
  }

  async function resolvePlayerObject(ownerId, targetId) {
    const owner = __omp.players.at(ownerId);
    if (!owner || !createPlayerObject) {
      return;
    }

    const objectPool = ensurePlayerEntityPool(__omp.playerObjects, owner);
    const playerPool = __omp.players;
    __omp.players = new Proxy(
      (id) => playerPool.at(id),
      {
        get: (_target, property) => {
          const value = playerPool[property];
          return typeof value === "function" ? value.bind(playerPool) : value;
        }
      }
    );

    let createResult;
    try {
      createResult = createPlayerObject(0, ownerId, targetId);
    } finally {
      __omp.players = playerPool;
    }
    await createResult;
    return objectPool.at(targetId);
  }

  async function invokePlayerEntityCreate(createListener, ownerId, entityId) {
    const playerPool = __omp.players;
    __omp.players = new Proxy(
      (id) => playerPool.at(id),
      {
        get: (_target, property) => {
          const value = playerPool[property];
          return typeof value === "function" ? value.bind(playerPool) : value;
        }
      }
    );

    let createResult;
    try {
      createResult = createListener(0, ownerId, entityId);
    } finally {
      __omp.players = playerPool;
    }
    await createResult;
  }

  rawEmitter.removeAllListeners("playerClickTextDraw");
  rawEmitter.on("playerClickTextDraw", async (badRet, playerPtr, textdrawId) => {
    const player = __omp.players.get(playerPtr);
    if (!player || !createTextDraw) {
      throw new Error(`Unable to resolve playerClickTextDraw: player=${playerPtr} textdraw_id=${textdrawId}`);
    }
    await createTextDraw(0, textdrawId);
    const textdraw = __omp.textdraws.at(textdrawId);
    if (!textdraw) {
      throw new Error(`Unable to resolve playerClickTextDraw: player=${playerPtr} textdraw_id=${textdrawId}`);
    }
    return dispatchTypedEvent("playerClickTextDraw", badRet, player, textdraw);
  });

  rawEmitter.removeAllListeners("playerClickPlayerTextDraw");
  rawEmitter.on("playerClickPlayerTextDraw", async (badRet, playerPtr, textdrawId) => {
    const player = __omp.players.get(playerPtr);
    if (!player || !createPlayerTextDraw) {
      throw new Error(`Unable to resolve playerClickPlayerTextDraw: player=${playerPtr} textdraw_id=${textdrawId}`);
    }

    const textdrawPool = ensurePlayerEntityPool(__omp.playerTextDraws, player);
    await invokePlayerEntityCreate(createPlayerTextDraw, player.getID(), textdrawId);
    const textdraw = textdrawPool.at(textdrawId);
    if (!textdraw) {
      throw new Error(`Unable to resolve playerClickPlayerTextDraw: player=${playerPtr} textdraw_id=${textdrawId}`);
    }
    return dispatchTypedEvent("playerClickPlayerTextDraw", badRet, player, textdraw);
  });

  rawEmitter.removeAllListeners("objectMove");
  rawEmitter.on("objectMove", async (badRet, objectId) => {
    const object = await resolveObject(objectId);
    if (!object) {
      throw new Error(`Unable to resolve objectMove: object_id=${objectId}`);
    }
    return dispatchTypedEvent("objectMove", badRet, object);
  });

  rawEmitter.removeAllListeners("playerObjectMove");
  rawEmitter.on("playerObjectMove", async (badRet, playerPtr, ownerId, objectId) => {
    const player = __omp.players.get(playerPtr);
    const object = await resolvePlayerObject(ownerId, objectId);
    if (!player || !object) {
      throw new Error(`Unable to resolve playerObjectMove: player=${playerPtr} owner_id=${ownerId} object_id=${objectId}`);
    }
    return dispatchTypedEvent("playerObjectMove", badRet, player, object);
  });

  rawEmitter.removeAllListeners("playerEditObject");
  rawEmitter.on("playerEditObject", async (badRet, playerPtr, objectId, ...args) => {
    const player = __omp.players.get(playerPtr);
    const object = await resolveObject(objectId);
    if (!player || !object) {
      throw new Error(`Unable to resolve playerEditObject: player=${playerPtr} object_id=${objectId}`);
    }
    return dispatchTypedEvent("playerEditObject", badRet, player, object, ...args);
  });

  rawEmitter.removeAllListeners("playerEditPlayerObject");
  rawEmitter.on("playerEditPlayerObject", async (badRet, playerPtr, ownerId, objectId, ...args) => {
    const player = __omp.players.get(playerPtr);
    const object = await resolvePlayerObject(ownerId, objectId);
    if (!player || !object) {
      throw new Error(`Unable to resolve playerEditPlayerObject: player=${playerPtr} owner_id=${ownerId} object_id=${objectId}`);
    }
    return dispatchTypedEvent("playerEditPlayerObject", badRet, player, object, ...args);
  });

  rawEmitter.removeAllListeners("playerSelectObject");
  rawEmitter.on("playerSelectObject", async (badRet, playerPtr, objectId, ...args) => {
    const player = __omp.players.get(playerPtr);
    const object = await resolveObject(objectId);
    if (!player || !object) {
      throw new Error(`Unable to resolve playerSelectObject: player=${playerPtr} object_id=${objectId}`);
    }
    return dispatchTypedEvent("playerSelectObject", badRet, player, object, ...args);
  });

  rawEmitter.removeAllListeners("playerSelectPlayerObject");
  rawEmitter.on("playerSelectPlayerObject", async (badRet, playerPtr, ownerId, objectId, ...args) => {
    const player = __omp.players.get(playerPtr);
    const object = await resolvePlayerObject(ownerId, objectId);
    if (!player || !object) {
      throw new Error(`Unable to resolve playerSelectPlayerObject: player=${playerPtr} owner_id=${ownerId} object_id=${objectId}`);
    }
    return dispatchTypedEvent("playerSelectPlayerObject", badRet, player, object, ...args);
  });

  rawEmitter.removeAllListeners("playerPickUpPickup");
  rawEmitter.on("playerPickUpPickup", async (badRet, playerPtr, pickupPtr) => {
    const player = __omp.players.get(playerPtr);
    const pickup = __omp.pickups.get(pickupPtr);
    if (!player || !pickup) {
      throw new Error(`Unable to resolve playerPickUpPickup: player=${playerPtr} pickup=${pickupPtr}`);
    }
    return dispatchTypedEvent("playerPickUpPickup", badRet, player, pickup);
  });

  rawEmitter.removeAllListeners("playerShotVehicle");
  rawEmitter.on("playerShotVehicle", async (badRet, playerPtr, vehiclePtr, ...args) => {
    const player = __omp.players.get(playerPtr);
    const vehicle = __omp.vehicles.get(vehiclePtr);
    if (!player || !vehicle) {
      throw new Error(`Unable to resolve playerShotVehicle: player=${playerPtr} vehicle=${vehiclePtr}`);
    }
    return dispatchTypedEvent("playerShotVehicle", badRet, player, vehicle, ...args);
  });

  rawEmitter.removeAllListeners("playerShotObject");
  rawEmitter.on("playerShotObject", async (badRet, playerPtr, objectId, ...args) => {
    const player = __omp.players.get(playerPtr);
    const object = await resolveObject(objectId);
    if (!player || !object) {
      throw new Error(`Unable to resolve playerShotObject: player=${playerPtr} object_id=${objectId}`);
    }
    return dispatchTypedEvent("playerShotObject", badRet, player, object, ...args);
  });

  rawEmitter.removeAllListeners("playerShotPlayerObject");
  rawEmitter.on("playerShotPlayerObject", async (badRet, playerPtr, ownerId, targetId, ...args) => {
    const player = __omp.players.get(playerPtr);
    const target = await resolvePlayerObject(ownerId, targetId);
    if (!player || !target) {
      throw new Error(`Unable to resolve playerShotPlayerObject: player=${playerPtr} owner_id=${ownerId} target_id=${targetId}`);
    }
    return dispatchTypedEvent("playerShotPlayerObject", badRet, player, target, ...args);
  });
}

const setOmpNodeLibraryFunction = __internal_setOmpNodeLibraryFunction;
__internal_setOmpNodeLibraryFunction = (initializer) => {
  setOmpNodeLibraryFunction(async (...args) => {
    await initializer(...args);
    patchIncorrectEventCasts();
  });
}

__omp = {
  ...__omp,
  resource: __internal_resource,
  log: __internal_omp.log,
  on: addListener,
  addListener: addListener,
  removeListener: removeListener,
  removeAllListeners: removeAllListeners
};

(async () => {
  const resource = __internal_resource;

  process.on("uncaughtException", (err) => {
    reportRuntimeIssue("uncaught-exception", err);
  });

  process.on("unhandledRejection", (reason) => {
    reportRuntimeIssue("unhandled-rejection", reason);
  });

  process.on("warning", (warning) => {
    reportRuntimeIssue("warning", warning);
  });

  // Allows users to use "localhost" address instead of 127.0.0.1 for tcp connections (e.g. database)
  // https://github.com/nodejs/node/issues/40702#issuecomment-958157082
  dns.setDefaultResultOrder('ipv4first');

  startError = false;
  try {
    const config = __internal_inspectorConfig;
    if (config.enabled) {
      const host = config.host ?? "127.0.0.1";
      const port = config.port ?? 9229;
      const wait = config.wait ?? false;

      inspector.open(port, host, wait);
    }

    // Get the path to the main file for this resource, and load it
    const _path = path.resolve(resource.path, resource.entryFile);
    await esmLoader.import(url.pathToFileURL(_path).toString(), "", {});

  } catch (e) {
    reportRuntimeIssue("resource-start-error", e);
    startError = true;
  }

  __internal_setEventHandlerFunction(__internal_globalEventHandler)
  __internal_resourceLoaded(resource.name, startError);
})();
)";
